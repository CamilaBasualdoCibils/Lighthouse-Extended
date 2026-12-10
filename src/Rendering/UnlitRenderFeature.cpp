#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include "MaterialTextureBindings.hpp"
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>
#include <Lighthouse/Engine/Rendering/RenderMesh.hpp>

#include <algorithm>
#include <cstring>
#include <type_traits>

namespace Lighthouse
{
namespace
{
constexpr auto colorFormat = ImageFormat::RGBA8Srgb;
constexpr auto depthFormat = ImageFormat::Depth32;

namespace Graph = Extended::Materials;
constexpr std::uint32_t textureBinding = 3;
constexpr std::uint32_t graphParameterBinding = 4;
constexpr std::uint32_t baseColorBinding = 5;

Vec4 BaseColor(const MaterialHandle& material)
{
  if (material)
  {
    const auto source = material.GetSource();
    if (const auto* gltf = std::get_if<GLTFMaterial>(&source))
      return gltf->asset->materials.at(gltf->material).baseColorFactor;
    if (const auto* owned = std::get_if<OwnedMaterial>(&source))
      return owned->data.baseColorFactor;
  }
  return Vec4(1);
}

TextureHandle BaseColorTexture(const MaterialHandle& material)
{
  if (material)
  {
    const auto& bindings = material.GetTextures();
    if (const auto entry = bindings.find("baseColor"); entry != bindings.end())
      return entry->second;
  }
  return {};
}

struct ScenePipeline
{
  explicit ScenePipeline(IRenderDevice& device) : device(device) {}
  ~ScenePipeline()
  {
    if (pipeline) device.DestroyPipeline(pipeline);
    if (layout) device.DestroyPipelineLayout(layout);
    if (setLayout) device.DestroyDescriptorSetLayout(setLayout);
    if (fragment) device.DestroyModule(fragment);
  }

  IRenderDevice& device;
  GraphicsPipelineHandle pipeline{};
  PipelineLayoutHandle layout{};
  DescriptorSetLayoutHandle setLayout{};
  ShaderModuleHandle fragment{};
};

struct SceneDraw
{
  struct DrawBinding
  {
    DescriptorSetHandle set{};
    BufferHandle parameters{};
    std::uint64_t materialRevision{};
  };
  struct Camera
  {
    BufferHandle buffer{};
    std::vector<DrawBinding> draws;
  };
  struct DrawState
  {
    const ScenePipeline* pipeline;
    MaterialHandle material;
    std::shared_ptr<const Graph::MaterialInstance> instance;
    std::uint64_t texture{};
  };
  struct SampledTexture
  {
    ImportedRenderGraphImage image{};
    ImportedRenderGraphImage::Desc desc{};
    SamplerHandle sampler{};
    bool generateMipmaps{};
  };
  using TextureImages = std::map<std::uint64_t, RenderGraphResource>;

  explicit SceneDraw(IRenderDevice& renderDevice) : device(renderDevice), graphTextures(renderDevice) {}
  ~SceneDraw()
  {
    for (const auto& camera : cameras)
    {
      for (const auto& draw : camera.draws)
      {
        if (draw.set) device.DestroyDescriptorSet(draw.set);
        if (draw.parameters) device.DestroyBuffer(draw.parameters);
      }
      if (camera.buffer) device.DestroyBuffer(camera.buffer);
    }
    for (const auto& [id, texture] : textures)
    {
      if (texture.sampler) device.DestroySampler(texture.sampler);
      if (texture.image.viewHandle) device.DestroyImageView(texture.image.viewHandle);
      if (texture.image.handle) device.DestroyImage(texture.image.handle);
    }
    texturedPipeline.reset();
    solidPipeline.reset();
    graphPipelines.clear();
    if (vertex) device.DestroyModule(vertex);
  }

  std::unique_ptr<ScenePipeline> CreatePipeline(const Shader& shader, std::uint32_t parameterBinding,
                                                bool textured = false, const Graph::TextureParameterDefinitions& textures = {})
  {
    auto result = std::make_unique<ScenePipeline>(device);
    result->fragment = device.CreateShaderModule(shader);
    DescriptorSetLayoutDesc bindings{.bindings = {
        {.binding = 0, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 1, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 2, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex}}};
    bindings.bindings.push_back({.binding = parameterBinding, .type = DescriptorType::UniformBuffer,
                                 .stages = ShaderStageFlags::Fragment});
    if (textured)
      bindings.bindings.push_back({.binding = textureBinding, .type = DescriptorType::CombinedImageSampler,
                                   .stages = ShaderStageFlags::Fragment});
    MaterialTextureBindings::DeclareLayout(bindings, textures);
    result->setLayout = device.CreateDescriptorSetLayout(bindings);
    result->layout = device.CreatePipelineLayout({.sets = {result->setLayout}, .drawIndex = true});
    result->pipeline = device.CreatePipeline({
        .vertexShader = vertex,
        .fragmentShader = result->fragment,
        .vertexLayout = {
            .bindings = {{.stride = sizeof(MeshPage::Vertex)}},
            .attributes = {{.location = 0, .format = VertexFormat::Float3,
                            .offset = offsetof(MeshPage::Vertex, position)},
                           {.location = 1, .format = VertexFormat::Float2,
                            .offset = offsetof(MeshPage::Vertex, uv)},
                           {.location = 2, .format = VertexFormat::Float4, .offset = offsetof(MeshPage::Vertex, textureUV)}}},
        .topology = PrimitiveTopology::TriangleList,
        .colorFormats = {colorFormat},
        .depthFormat = depthFormat,
        .layout = result->layout,
        .depthStencil = {.depthTest = true, .depthWrite = true}});
    if (!result->pipeline)
      throw std::runtime_error("Unlit pipeline creation failed");
    return result;
  }

  const ScenePipeline& GraphPipeline(const Graph::MaterialSystem& materials,
                                     const std::shared_ptr<const Graph::Material>& graph,
                                     std::string_view entrySource, bool textured)
  {
    const auto key = std::pair(graph, textured);
    if (const auto cached = graphPipelines.find(key); cached != graphPipelines.end())
      return *cached->second;
    auto module = materials.Compile(*graph);
    if (module.domain != "lighthouse.surface" || module.shadingType != "lighthouse.unlit")
      throw std::invalid_argument("Unlit render feature requires a Surface Unlit material");

    // One float4 register per exposed value makes packing identical on both
    // backends. This layout is private to the Unlit pass.
    std::string source = "import lighthouse_surface;\nimport " + module.evaluation.name +
        ";\n#define LIGHTHOUSE_GRAPH_FRAGMENT\n" + MaterialTextureBindings::Samplers(module.textureParameters) +
        "struct UnlitParameters { float4 values[" +
        std::to_string(std::max<std::size_t>(1, module.parameters.size()) + 2 * module.textureParameters.size()) +
        "]; };\n[[vk::binding(4, 0)]] ConstantBuffer<UnlitParameters> parameters;\n"
        "MaterialParameters LoadGraphParameters(float4 textureUV) { MaterialParameters value;\n";
    std::size_t slot = 0;
    constexpr std::string_view swizzles[] = {".x", ".xy", ".xyz", ""};
    for (const auto& [name, parameter] : module.parameters)
      source += "value." + name + " = parameters.values[" + std::to_string(slot++) +
          "]" + std::string(swizzles[static_cast<std::size_t>(parameter.type)]) + ";\n";
    source += MaterialTextureBindings::LoadSamples(module.textureParameters, std::max<std::size_t>(1, slot));
    source += "return value; }\n";
    if (textured)
      source += "#define LIGHTHOUSE_GRAPH_TEXTURED\n";
    source += entrySource;
    module.dependencies.push_back(std::move(module.evaluation));
    const auto fragment = Extended::CompileSlang({"unlit_graph_pass", std::move(source)},
        ShaderStage::Fragment, "GraphPS", module.dependencies);
    return *graphPipelines.emplace(key, CreatePipeline(fragment, graphParameterBinding, textured, module.textureParameters)).first->second;
  }

  static std::vector<Vec4> Pack(const Graph::MaterialInstance& instance)
  {
    std::vector<Vec4> data;
    for (const auto& [name, definition] : instance.GetMaterial()->parameters)
    {
      Vec4 slot(0.0f);
      std::visit([&](const auto& value)
      {
        if constexpr (std::is_same_v<std::decay_t<decltype(value)>, float>)
          slot.x = value;
        else
          for (int component = 0; component < value.length(); ++component)
            slot[component] = value[component];
      }, instance.Get(name));
      data.push_back(slot);
    }
    if (data.empty())
      data.emplace_back(0.0f);
    return data;
  }

  void ResolveTexture(const TextureHandle& source)
  {
    if (textures.contains(source.GetID()))
      return;

    auto pixels = source.Resolve();
    if (pixels.format == ImageFormat::RGBA8)
      pixels.format = ImageFormat::RGBA8Srgb;
    auto& texture = textures.try_emplace(source.GetID()).first->second;
    const auto desc = pixels.ToImageDesc();
    texture.desc = {desc.width, desc.height, desc.format, desc.usage};
    texture.image.handle = device.CreateImage(desc);
    texture.image.viewHandle = device.CreateImageView(
        {.image = texture.image.handle, .mipLevelCount = desc.mipLevels});
    texture.image.layout = device.GetImageLayout(texture.image.handle);
    texture.image.subresource.mipLevelCount = desc.mipLevels;
    texture.generateMipmaps = pixels.generateMipmaps && desc.mipLevels > 1;
    texture.sampler = device.CreateSampler(source.GetSampler());
  }

  void GenerateTextureMips()
  {
    std::unique_ptr<IRenderCommandList> commands;
    for (auto& [id, texture] : textures)
    {
      if (!texture.generateMipmaps)
        continue;
      if (!commands)
      {
        commands = device.CreateCommandList(0);
        commands->Begin();
      }
      commands->GenMipMaps({.image = texture.image.handle, .oldLayout = texture.image.layout});
      texture.image.layout = ImageLayout::ShaderReadOnly;
    }
    if (commands)
    {
      commands->End();
      auto& queue = *device.GetQueue(0);
      queue.Submit(*commands);
      queue.WaitIdle();
    }
  }

  TextureImages ImportTextures(RenderGraph& graph) const
  {
    TextureImages images;
    for (const auto& [id, texture] : textures)
      images.emplace(id, graph.Import("Unlit base color texture", texture.desc, texture.image));
    return images;
  }

  void CreateMaterialBindings(DrawBinding& binding, const DrawState& draw)
  {
    binding.set = device.CreateDescriptorSet({draw.pipeline->setLayout});
    auto values = draw.instance ? Pack(*draw.instance) : std::vector{BaseColor(draw.material)};
    if (draw.instance)
    {
      MaterialTextureBindings::AppendCoordinates(values, draw.material);
      graphTextures.Bind(binding.set, draw.material);
    }
    const auto bytes = std::as_bytes(std::span(values));
    binding.parameters = device.CreateBuffer({
        .size = bytes.size(), .usage = BufferUsage::Uniform, .initialData = bytes,
        .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
    binding.materialRevision = draw.material.GetRevision();
    const DescriptorWrite write{.binding = draw.instance ? graphParameterBinding : baseColorBinding,
        .resource = DescriptorBufferInfo{binding.parameters}};
    device.UpdateDescriptorSet(binding.set, std::span(&write, 1));
  }

  void Initialize(std::span<const MeshPage> pages, std::size_t viewCount,
                  const Graph::MaterialSystem& materials)
  {
    const Extended::SlangSource source{"unlit_scene", ExtendedEmbedded::ReadText("unlit/Scene.slang")};
    for (const auto& page : pages)
      for (const auto& draw : page.draws)
      {
        if (!vertex)
          vertex = device.CreateShaderModule(Extended::CompileSlang(source, ShaderStage::Vertex, "SceneVS"));
        auto material = materials.GetUnlitMaterialInstance(draw.material);
        auto instance = material.GetGraphInstance();
        const auto texture = instance && instance->GetMaterial()->textureParameters.contains("baseColor")
            ? TextureHandle{} : BaseColorTexture(material);
        if (texture)
          ResolveTexture(texture);
        if (instance)
        {
          const auto& pipeline = GraphPipeline(materials, instance->GetMaterial(), source.source, bool(texture));
          draws.push_back({&pipeline, std::move(material), std::move(instance), texture.GetID()});
        }
        else
        {
          auto& pipeline = texture ? texturedPipeline : solidPipeline;
          if (!pipeline)
          {
            const auto fragment = Extended::CompileSlang(
                source, ShaderStage::Fragment, texture ? "TexturePS" : "SolidPS");
            pipeline = CreatePipeline(fragment, baseColorBinding, bool(texture));
          }
          draws.push_back({pipeline.get(), std::move(material), {}, texture.GetID()});
        }
      }
    if (draws.empty())
      return;

    GenerateTextureMips();
    cameras.resize(viewCount);
    for (auto& camera : cameras)
    {
      camera.buffer = device.CreateBuffer({
          .size = sizeof(Mat4),
          .usage = BufferUsage::Uniform,
          .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
      camera.draws.reserve(draws.size());
      for (const auto& draw : draws)
        CreateMaterialBindings(camera.draws.emplace_back(), draw);
    }
  }

  void Write(BufferHandle buffer, std::span<const std::byte> data)
  {
    auto mapped = device.MapMemory(buffer);
    std::memcpy(mapped.data(), data.data(), data.size());
    device.FlushMappedMemoryRange(buffer, 0, data.size());
    device.UnmapMemory(buffer);
  }

  void Draw(IRenderCommandList& commands, FrameGraphPassResources& resources,
            std::span<const MeshPage> pages, const TextureImages& images,
            std::size_t eye, const Mat4& matrix)
  {
    if (draws.empty())
      return;
    auto& camera = cameras[eye];
    Write(camera.buffer, std::as_bytes(std::span(&matrix, 1)));
    const auto buffer = [&](RenderGraphResource id)
    {
      return resources.get<ImportedRenderGraphBuffer>(id).handle;
    };
    std::size_t drawIndex = 0;
    for (const auto& page : pages)
    {
      GraphicsPipelineHandle bound{};
      for (std::uint32_t j = 0; j < page.draws.size(); ++j)
      {
        const auto& draw = page.draws[j];
        const auto& state = draws[drawIndex];
        auto& binding = camera.draws[drawIndex++];
        if (bound != state.pipeline->pipeline)
        {
          bound = state.pipeline->pipeline;
          commands.BindPipeline(bound);
          commands.BindVertexBuffer(buffer(page.vertices), sizeof(MeshPage::Vertex));
          commands.BindIndexBuffer(buffer(page.indices));
        }
        const std::array writes{
            DescriptorWrite{.binding = 0, .resource = DescriptorBufferInfo{camera.buffer}},
            DescriptorWrite{.binding = 1, .resource = DescriptorBufferInfo{buffer(page.instances)}},
            DescriptorWrite{.binding = 2, .resource = DescriptorBufferInfo{buffer(page.transforms)}}};
        device.UpdateDescriptorSet(binding.set, writes);
        if (state.instance && binding.materialRevision != state.material.GetRevision())
        {
          auto values = Pack(*state.instance);
          MaterialTextureBindings::AppendCoordinates(values, state.material);
          graphTextures.Bind(binding.set, state.material);
          Write(binding.parameters, std::as_bytes(std::span(values)));
          binding.materialRevision = state.material.GetRevision();
        }
        if (state.texture)
        {
          const auto image = resources.get<ImportedRenderGraphImage>(images.at(state.texture)).viewHandle;
          const DescriptorWrite texture{.binding = textureBinding,
              .resource = DescriptorImageInfo{image, textures.at(state.texture).sampler}};
          device.UpdateDescriptorSet(binding.set, std::span(&texture, 1));
        }
        commands.BindDescriptorSet(0, binding.set);
        commands.SetDrawIndex(j);
        commands.DrawIndexedRange(draw.indexCount, draw.firstIndex, 0);
      }
    }
  }

  IRenderDevice& device;
  MaterialTextureBindings graphTextures;
  ShaderModuleHandle vertex{};
  std::unique_ptr<ScenePipeline> solidPipeline, texturedPipeline;
  std::map<std::uint64_t, SampledTexture> textures;
  std::map<std::pair<std::shared_ptr<const Graph::Material>, bool>,
           std::unique_ptr<ScenePipeline>> graphPipelines;
  std::vector<DrawState> draws;
  std::vector<Camera> cameras;
};
RenderFeatureResult BuildSceneGraph(RenderFeatureBuildContext& context,
                                    SceneProvider& scene, const Graph::MaterialSystem& materials)
{
  RenderFeatureResult result;
  auto& colors = result.outputs[UnlitRenderFeature::ColorOutput];
  auto draw = std::make_shared<SceneDraw>(context.device);
  const auto pages = scene.BuildGraph({context.graph});
  draw->Initialize(pages, context.family.views.size(), materials);
  const auto textures = draw->ImportTextures(context.graph);

  for (std::size_t i = 0; i < context.family.views.size(); ++i)
  {
    const auto& view = context.family.views[i];
    const auto size = view.resolution;
    struct Pass
    {
      RenderGraphResource color, depth;
      std::vector<MeshPage> pages;
      SceneDraw::TextureImages textures;
    };
    const auto& pass = context.graph.AddPass<Pass>(
        "Unlit",
        [size, &pages, &textures](RenderGraph::Builder& builder, Pass& data)
        {
          data.pages = pages;
          for (const auto& [id, texture] : textures)
            data.textures.emplace(id, builder.Read(texture));
          for (auto& page : data.pages)
          {
            page.vertices = builder.Read(page.vertices);
            page.indices = builder.Read(page.indices);
            page.instances = builder.Read(page.instances);
            page.transforms = builder.Read(page.transforms);
          }
          data.color = builder.Write(builder.Create<RenderGraphImage>(
              "Unlit color",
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
            draw->Draw(commands, resources, data.pages, data.textures, i, frame->views[i].ViewProjection());
          commands.EndRendering();
        });
    colors.push_back({.view = view.id, .image = pass.color,
                      .viewport = {0, 0, size.x, size.y},
                      .format = colorFormat, .encoding = RenderColorEncoding::SRGB});
  }
  return result;
}
} // namespace

UnlitRenderFeature::UnlitRenderFeature(std::shared_ptr<SceneProvider> provider,
    std::shared_ptr<const Graph::MaterialSystem> materials)
    : IRenderFeature(std::move(provider)), m_materials(std::move(materials))
{
  if (!m_materials)
  {
    auto builtins = std::make_shared<Graph::MaterialSystem>();
    builtins->RegisterBuiltins();
    m_materials = std::move(builtins);
  }
}

RenderFeatureResult UnlitRenderFeature::BuildGraph(RenderFeatureBuildContext& context)
{
  return BuildSceneGraph(context, GetSceneProvider(), *m_materials);
}

} // namespace Lighthouse
