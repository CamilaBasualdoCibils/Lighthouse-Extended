#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Wireframe/WireframeRenderFeature.hpp>
#include <Lighthouse/Engine/Assets/ShaderCompiler.hpp>
#include <Lighthouse/Engine/Rendering/RenderMesh.hpp>

#include <cstring>

namespace Lighthouse
{
namespace
{
constexpr auto colorFormat = ImageFormat::RGBA8Srgb;
constexpr auto depthFormat = ImageFormat::Depth32;

struct SceneDraw
{
  struct Camera
  {
    BufferHandle buffer{};
    std::vector<DescriptorSetHandle> sets;
  };

  SceneDraw(IRenderDevice& renderDevice, bool lines) : device(renderDevice), wireframe(lines) {}
  ~SceneDraw()
  {
    for (const auto& camera : cameras)
    {
      for (auto set : camera.sets)
        if (set) device.DestroyDescriptorSet(set);
      if (camera.buffer) device.DestroyBuffer(camera.buffer);
    }
    if (pipeline) device.DestroyPipeline(pipeline);
    if (layout) device.DestroyPipelineLayout(layout);
    if (setLayout) device.DestroyDescriptorSetLayout(setLayout);
    if (fragment) device.DestroyModule(fragment);
    if (vertex) device.DestroyModule(vertex);
  }

  void Initialize(std::size_t drawCount, std::size_t viewCount)
  {
    if (!drawCount)
      return;
    vertex = device.CreateShaderModule(ShaderCompiler::Compile(R"(#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec2 texCoord;
layout(set=0,binding=0) uniform Camera { mat4 viewProjection; } camera;
layout(set=0,binding=1,std430) readonly buffer Instances { uvec4 values[]; } instances;
layout(set=0,binding=2,std430) readonly buffer Transforms { mat4 values[]; } transforms;
layout(push_constant) uniform DrawIndex { uint index; } EESG_draw;
layout(location=0) out vec2 uv;
void main() {
  uvec4 instance = instances.values[EESG_draw.index];
  gl_Position = camera.viewProjection * transforms.values[instance.y] * vec4(position, 1);
  uv = texCoord;
}
)", {.stage = ShaderStage::Vertex}));
    fragment = device.CreateShaderModule(ShaderCompiler::Compile(wireframe ? R"(#version 450
layout(location=0) out vec4 color;
void main() { color = vec4(0.32, 0.68, 0.95, 1); }
)" : R"(#version 450
layout(location=0) in vec2 uv;
layout(set=0,binding=3) uniform sampler2D albedo;
layout(location=0) out vec4 color;
void main() { color = texture(albedo, uv); }
)", {.stage = ShaderStage::Fragment}));
    DescriptorSetLayoutDesc bindings{.bindings = {
        {.binding = 0, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 1, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 2, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex}}};
    if (!wireframe)
      bindings.bindings.push_back({.binding = 3, .type = DescriptorType::CombinedImageSampler,
                                   .stages = ShaderStageFlags::Fragment});
    setLayout = device.CreateDescriptorSetLayout(bindings);
    layout = device.CreatePipelineLayout({.sets = {setLayout}, .drawIndex = true});
    pipeline = device.CreatePipeline({
        .vertexShader = vertex,
        .fragmentShader = fragment,
        .vertexLayout = {
            .bindings = {{.stride = sizeof(MeshPage::Vertex)}},
            .attributes = {{.location = 0, .format = VertexFormat::Float3,
                            .offset = offsetof(MeshPage::Vertex, position)},
                           {.location = 1, .format = VertexFormat::Float2,
                            .offset = offsetof(MeshPage::Vertex, uv)}}},
        .topology = wireframe ? PrimitiveTopology::LineList : PrimitiveTopology::TriangleList,
        .colorFormats = {colorFormat},
        .depthFormat = depthFormat,
        .layout = layout,
        .depthStencil = {.depthTest = true, .depthWrite = true}});
    cameras.resize(viewCount);
    for (auto& camera : cameras)
    {
      camera.buffer = device.CreateBuffer({
          .size = sizeof(Mat4),
          .usage = BufferUsage::Uniform,
          .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
      camera.sets.reserve(drawCount);
      for (std::size_t i = 0; i < drawCount; ++i)
        camera.sets.push_back(device.CreateDescriptorSet({setLayout}));
    }
  }

  void Draw(IRenderCommandList& commands, FrameGraphPassResources& resources,
            std::span<const MeshPage> pages, std::size_t eye, const Mat4& matrix)
  {
    if (pages.empty())
      return;
    const auto& camera = cameras[eye];
    auto mapped = device.MapMemory(camera.buffer);
    std::memcpy(mapped.data(), &matrix, sizeof(matrix));
    device.FlushMappedMemoryRange(camera.buffer, 0, sizeof(matrix));
    device.UnmapMemory(camera.buffer);
    commands.BindPipeline(pipeline);
    const auto buffer = [&](RenderGraphResource id)
    {
      return resources.get<ImportedRenderGraphBuffer>(id).handle;
    };
    std::size_t setIndex = 0;
    for (const auto& page : pages)
    {
      commands.BindVertexBuffer(buffer(page.vertices), sizeof(MeshPage::Vertex));
      commands.BindIndexBuffer(buffer(wireframe ? page.wireIndices : page.indices));
      for (std::uint32_t j = 0; j < page.draws.size(); ++j)
      {
        const auto& draw = page.draws[j];
        const auto set = camera.sets[setIndex++];
        const std::array writes{
            DescriptorWrite{.binding = 0, .resource = DescriptorBufferInfo{camera.buffer}},
            DescriptorWrite{.binding = 1, .resource = DescriptorBufferInfo{buffer(page.instances)}},
            DescriptorWrite{.binding = 2, .resource = DescriptorBufferInfo{buffer(page.transforms)}}};
        device.UpdateDescriptorSet(set, writes);
        if (!wireframe)
        {
          const auto& albedo = page.albedos[draw.albedo];
          const auto view = resources.get<ImportedRenderGraphImage>(albedo.image).viewHandle;
          const DescriptorWrite texture{.binding = 3,
              .resource = DescriptorImageInfo{view, albedo.sampler}};
          device.UpdateDescriptorSet(set, std::span(&texture, 1));
        }
        commands.BindDescriptorSet(0, set);
        commands.SetDrawIndex(j);
        const std::uint32_t indexMultiplier = wireframe ? 2 : 1;
        commands.DrawIndexedRange(draw.indexCount * indexMultiplier,
                                  draw.firstIndex * indexMultiplier, 0);
      }
    }
  }

  IRenderDevice& device;
  bool wireframe;
  ShaderModuleHandle vertex{}, fragment{};
  DescriptorSetLayoutHandle setLayout{};
  PipelineLayoutHandle layout{};
  GraphicsPipelineHandle pipeline{};
  std::vector<Camera> cameras;
};
RenderFeatureResult BuildSceneGraph(RenderFeatureBuildContext& context,
                                    SceneProvider& scene, std::uint32_t colorOutput,
                                    bool wireframe)
{
  RenderFeatureResult result;
  auto& colors = result.outputs[colorOutput];
  auto draw = std::make_shared<SceneDraw>(context.device, wireframe);
  const auto pages = scene.BuildGraph({context.graph});
  std::size_t drawCount = 0;
  for (const auto& page : pages)
    drawCount += page.draws.size();
  draw->Initialize(drawCount, context.family.views.size());

  for (std::size_t i = 0; i < context.family.views.size(); ++i)
  {
    const auto& view = context.family.views[i];
    const auto size = view.resolution;
    struct Pass
    {
      RenderGraphResource color, depth;
      std::vector<MeshPage> pages;
    };
    const auto& pass = context.graph.AddPass<Pass>(
        wireframe ? "Wireframe" : "Unlit",
        [size, &pages, wireframe](RenderGraph::Builder& builder, Pass& data)
        {
          data.pages = pages;
          for (auto& page : data.pages)
          {
            page.vertices = builder.Read(page.vertices);
            if (wireframe)
            {
              if (page.wireIndices == kInvalidGraphResource)
                throw std::logic_error("Wireframe requires a SceneMeshView with wire indices enabled");
              page.wireIndices = builder.Read(page.wireIndices);
            }
            else
            {
              page.indices = builder.Read(page.indices);
              for (auto& albedo : page.albedos)
                albedo.image = builder.Read(albedo.image);
            }
            page.instances = builder.Read(page.instances);
            page.transforms = builder.Read(page.transforms);
          }
          data.color = builder.Write(builder.Create<RenderGraphImage>(
              wireframe ? "Wireframe color" : "Unlit color",
              {size.x, size.y, colorFormat,
               ImageUsage::Sampled | ImageUsage::ColorAttachment | ImageUsage::TransferSource}));
          data.depth = builder.Write(builder.Create<RenderGraphImage>(
              "Scene depth", {size.x, size.y, depthFormat, ImageUsage::DepthAttachment}));
        },
        [draw, frame = context.frame, size, i](const Pass& data,
            FrameGraphPassResources& resources, RenderGraphExecutePassContext& execute)
        {
          auto& commands = *execute.commandList;
          commands.BeginRendering({
              .colorAttachment = resources.get<RenderGraphImage>(data.color).viewHandle,
              .depthAttachment = resources.get<RenderGraphImage>(data.depth).viewHandle,
              .clearColor = true,
              .clearColorValue = {0.025f, 0.025f, 0.025f},
              .clearDepth = true,
              .width = size.x,
              .height = size.y});
          if (frame->active)
            draw->Draw(commands, resources, data.pages, i, frame->views[i].ViewProjection());
          commands.EndRendering();
        });
    colors.push_back({.view = view.id, .image = pass.color,
                      .viewport = {0, 0, size.x, size.y},
                      .format = colorFormat, .encoding = RenderColorEncoding::SRGB});
  }
  return result;
}
} // namespace

RenderFeatureResult UnlitRenderFeature::BuildGraph(RenderFeatureBuildContext& context)
{
  return BuildSceneGraph(context, GetSceneProvider(), ColorOutput, false);
}

RenderFeatureResult WireframeRenderFeature::BuildGraph(RenderFeatureBuildContext& context)
{
  return BuildSceneGraph(context, GetSceneProvider(), ColorOutput, true);
}
} // namespace Lighthouse
