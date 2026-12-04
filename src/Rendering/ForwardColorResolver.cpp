#include "ImageLayerViews.hpp"
#include "SceneColorResolver.hpp"
#include <Lighthouse/Engine/Assets/ShaderCompiler.hpp>
#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include <Lighthouse/Extended/World/HostBuffer.hpp>
#include <map>

namespace Lighthouse
{
namespace
{
struct Resolve
{
  IRenderDevice& device;
  Detail::ImageLayerViews layers;
  DescriptorSetLayoutHandle setLayout;
  PipelineLayoutHandle layout;
  ShaderModuleHandle vertex, fragment;
  GraphicsPipelineHandle pipeline;
  SamplerHandle sampler;
  DescriptorSetHandle set;
  BufferHandle parameters;
  explicit Resolve(IRenderDevice& device) : device(device), layers(device) {}
  void Initialize(ImageFormat format)
  {
    setLayout = device.CreateDescriptorSetLayout(
        {.bindings = {{.binding = 0,
                       .type = DescriptorType::CombinedImageSampler,
                       .stages = ShaderStageFlags::Fragment},
                      {.binding = 1,
                       .type = DescriptorType::UniformBuffer,
                       .stages = ShaderStageFlags::Fragment}}});
    layout = device.CreatePipelineLayout({.sets = {setLayout}});
    vertex = device.CreateShaderModule(ShaderCompiler::Compile(
        ExtendedEmbedded::ReadText("forward/Resolve.vert.glsl"),
        {.stage = ShaderStage::Vertex}));
    const bool srgb =
        format == ImageFormat::RGBA8Srgb || format == ImageFormat::BGRA8Srgb;
    const std::string source = std::string("#version 450\n") +
                               (srgb ? "#define SRGB_ATTACHMENT\n" : "") + R"(
layout(set=0,binding=0) uniform sampler2D sceneColor;
layout(set=0,binding=1,std140) uniform Region { vec4 source; vec4 destination; } region;
layout(location=0) out vec4 color;
void main() {
  vec2 relative=(gl_FragCoord.xy-region.destination.xy)/region.destination.zw;
  vec2 uv=(region.source.xy+relative*region.source.zw)/vec2(textureSize(sceneColor,0));
  vec4 value=texture(sceneColor,uv);
  vec3 mapped=max(value.rgb,vec3(0)); mapped=mapped/(1.0+mapped);
#ifndef SRGB_ATTACHMENT
  mapped=mix(12.92*mapped,1.055*pow(mapped,vec3(1.0/2.4))-0.055,greaterThan(mapped,vec3(0.0031308)));
#endif
  color=vec4(mapped,value.a);
})";
    fragment = device.CreateShaderModule(
        ShaderCompiler::Compile(source, {.stage = ShaderStage::Fragment}));
    pipeline = device.CreatePipeline({.vertexShader = vertex,
                                      .fragmentShader = fragment,
                                      .colorFormats = {format},
                                      .layout = layout});
    sampler =
        device.CreateSampler({.addressU = SamplerAddressMode::ClampToEdge,
                              .addressV = SamplerAddressMode::ClampToEdge});
    parameters = device.CreateBuffer(
        {.size = sizeof(Vec4) * 2,
         .usage = BufferUsage::Uniform,
         .memory = {.requiredAccess =
                        MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
    set = device.CreateDescriptorSet({.layout = setLayout});
  }
  ~Resolve()
  {
    if (set)
      device.DestroyDescriptorSet(set);
    if (parameters)
      device.DestroyBuffer(parameters);
    if (sampler)
      device.DestroySampler(sampler);
    if (pipeline)
      device.DestroyPipeline(pipeline);
    if (fragment)
      device.DestroyModule(fragment);
    if (vertex)
      device.DestroyModule(vertex);
    if (layout)
      device.DestroyPipelineLayout(layout);
    if (setLayout)
      device.DestroyDescriptorSetLayout(setLayout);
  }
};
} // namespace
void ResolveForwardSceneColor(RenderFeatureContext& frame,
                              RenderFeatureResult& output)
{
  std::map<RenderGraphResource, RenderGraphResource> versions;
  for (std::size_t i = 0; i < output.color.size(); ++i)
  {
    const auto source = output.color[i];
    auto target = frame.destinations[i];
    if (target.encoding != RenderColorEncoding::SRGB)
      throw std::runtime_error(
          "Forward resolver currently requires SDR sRGB output");
    const auto root = target.image;
    if (auto it = versions.find(root); it != versions.end())
      target.image = it->second;
    auto state = std::make_shared<Resolve>(frame.technique.device);
    state->Initialize(target.format);
    struct Data
    {
      RenderGraphResource input, destination;
    };
    const auto& pass = frame.technique.graph.AddPass<Data>(
        "Resolve scene view",
        [source, target](RenderGraph::Builder& builder, Data& data)
        {
          data.input = builder.Read(source.image);
          data.destination = builder.Write(builder.Read(target.image));
        },
        [state, source, target, family = frame.family](
            const Data& data, FrameGraphPassResources& resources,
            RenderGraphExecutePassContext& execute)
        {
          if (!family->active)
            return;
          ImageViewHandle destination;
          if (target.kind == RenderTargetKind::AcquiredOutput)
            destination = resources.get<ImportedOutputImage>(data.destination)
                              .currentImageView;
          else if (target.kind == RenderTargetKind::Image)
            destination = state->layers.Get(
                resources.get<RenderGraphImage>(data.destination),
                target.arrayLayer);
          else
            destination = state->layers.GetLayer(
                resources.get<ImportedRenderGraphImage>(data.destination)
                    .handle,
                target.arrayLayer, target.mipLevel);
          if (!destination)
            return;
          const auto sampled = state->layers.Get(
              resources.get<RenderGraphImage>(data.input), source.arrayLayer);
          const auto& s = source.viewport;
          const auto& t = target.viewport;
          const std::array regions{Vec4(s.x, s.y, s.width, s.height),
                                   Vec4(t.x, t.y, t.width, t.height)};
          WriteRetiredHostBuffer(state->device, state->parameters,
                                 std::as_bytes(std::span(regions)));
          const std::array writes{
              DescriptorWrite{.binding = 0,
                              .resource =
                                  DescriptorImageInfo{sampled, state->sampler}},
              DescriptorWrite{.binding = 1,
                              .resource =
                                  DescriptorBufferInfo{state->parameters}}};
          state->device.UpdateDescriptorSet(state->set, writes);
          auto& commands = *execute.commandList;
          commands.PipelineBarrier(
              {.memoryBarriers = std::array{MemoryBarrierDesc{
                   .srcStageMask = PipelineStage::ColorAttachmentOutput,
                   .srcAccessMask = PipelineAccess::ColorAttachmentWrite,
                   .dstStageMask = {PipelineStage::FragmentShader,
                                    PipelineStage::ColorAttachmentOutput},
                   .dstAccessMask = {PipelineAccess::ShaderSampledRead,
                                     PipelineAccess::ColorAttachmentWrite}}}});
          commands.BeginRendering({.colorAttachment = destination,
                                   .width = t.width,
                                   .height = t.height,
                                   .offsetX = int(t.x),
                                   .offsetY = int(t.y)});
          commands.BindPipeline(state->pipeline);
          commands.BindDescriptorSet(0, state->set);
          commands.Draw(PrimitiveTopology::TriangleList, 3, 0);
          commands.EndRendering();
        });
    versions[root] = pass.destination;
    output.color[i] = target;
    output.color[i].image = pass.destination;
  }
  for (auto& target : output.color)
  {
    // Shared array outputs all publish the final graph version.
    for (std::size_t i = 0; i < frame.destinations.size(); ++i)
      if (target.view == frame.destinations[i].view)
        target.image = versions.at(frame.destinations[i].image);
  }
}
} // namespace Lighthouse
