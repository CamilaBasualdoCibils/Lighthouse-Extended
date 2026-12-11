#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>

#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include <Lighthouse/Extended/Rendering/Resources/BindlessResourceTable.hpp>
#include <Lighthouse/Extended/Rendering/Resources/ResourceResolver.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace Lighthouse
{
namespace
{
namespace Graph = Extended::Materials;
constexpr auto colorFormat = ImageFormat::RGBA8Srgb;
constexpr auto depthFormat = ImageFormat::Depth32;

MaterialAsset LegacyAsset(const MaterialHandle& material)
{
  if (material)
  {
    const auto source = material.GetSource();
    if (const auto* gltf = std::get_if<GLTFMaterial>(&source))
      return gltf->asset->materials.at(gltf->material);
    if (const auto* owned = std::get_if<OwnedMaterial>(&source))
      return owned->data;
  }
  return {};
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

struct Pipeline
{
  explicit Pipeline(IRenderDevice& device) : device(device) {}
  ~Pipeline()
  {
    if (handle) device.DestroyPipeline(handle);
    if (layout) device.DestroyPipelineLayout(layout);
    if (fragment) device.DestroyModule(fragment);
  }

  IRenderDevice& device;
  ShaderModuleHandle fragment{};
  PipelineLayoutHandle layout{};
  GraphicsPipelineHandle handle{};
};

class UnlitDraw
{
public:
  UnlitDraw(IRenderDevice& device, std::shared_ptr<ResourceResolver> resolver)
      : m_device(device), m_resolver(std::move(resolver)) {}
  ~UnlitDraw()
  {
    for (auto& camera : m_cameras)
    {
      for (auto& draw : camera.pages)
      {
        if (draw.set) m_device.DestroyDescriptorSet(draw.set);
        if (draw.offsets) m_device.DestroyBuffer(draw.offsets);
      }
      if (camera.buffer) m_device.DestroyBuffer(camera.buffer);
    }
    m_pipelines.clear();
    if (m_setLayout) m_device.DestroyDescriptorSetLayout(m_setLayout);
    if (m_vertex) m_device.DestroyModule(m_vertex);
  }

  void Initialize(const Graph::MaterialSystem& materials, std::span<const MeshPage> pages,
                  std::size_t viewCount)
  {
    if (viewCount == 0)
      return;
    DescriptorSetLayoutDesc bindings{.bindings = {
        {.binding = 0, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 1, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 2, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 3, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Fragment},
        {.binding = 5, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Fragment}}};
    m_setLayout = m_device.CreateDescriptorSetLayout(bindings);
    const Extended::SlangSource shader{"unlit_scene", ExtendedEmbedded::ReadText("unlit/Scene.slang")};
    for (const auto& page : pages)
      for (const auto& draw : page.draws)
      {
        auto& object = m_objects.emplace_back();
        object.material = draw.material;
        object.source = draw.material;
        object.material = materials.GetUnlitMaterialInstance(draw.material);
        if (!object.material.GetGraphInstance())
          object.material = LegacyMaterial(materials, object.source);
        object.instance = object.material.GetGraphInstance();
        if (!m_vertex)
          m_vertex = m_device.CreateShaderModule(Extended::CompileSlang(shader, ShaderStage::Vertex, "SceneVS"));
        object.pipeline = &GetPipeline(materials, object.instance->GetMaterial(), shader.source);
        RequestMaterial(object);
      }
    if (!m_vertex)
      return;

    m_cameras.resize(viewCount);
    for (auto& camera : m_cameras)
    {
      camera.buffer = CreateUniform(sizeof(Mat4));
      camera.pages.reserve(pages.size());
      for (const auto& page : pages)
      {
        auto& binding = camera.pages.emplace_back();
        binding.offsets = m_device.CreateBuffer({.size = page.draws.size() * sizeof(std::uint32_t),
            .usage = BufferUsage::Storage,
            .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
        binding.set = m_device.CreateDescriptorSet({m_setLayout});
      }
    }
  }

  void Draw(IRenderCommandList& commands, FrameGraphPassResources& resources,
            std::span<const MeshPage> pages, std::size_t view, const Mat4& matrix,
            const Graph::MaterialSystem& materials)
  {
    if (m_cameras.empty())
      return;
    auto& camera = m_cameras.at(view);
    Write(camera.buffer, std::as_bytes(std::span(&matrix, 1)));
    const auto buffer = [&](RenderGraphResource id)
    {
      return resources.get<ImportedRenderGraphBuffer>(id).handle;
    };
    std::size_t objectIndex = 0;
    std::size_t pageIndex = 0;
    for (const auto& page : pages)
    {
      const auto pageStart = objectIndex;
      auto& binding = camera.pages.at(pageIndex++);
      std::vector<std::uint32_t> offsets(page.draws.size(), UINT32_MAX);
      BufferHandle materialBuffer{};
      for (std::uint32_t i = 0; i < page.draws.size(); ++i, ++objectIndex)
      {
        auto& object = m_objects[objectIndex];
        if (!object.pipeline)
          continue;
        if (object.revision != object.source.GetRevision())
        {
          if (!object.source.GetGraphInstance())
            object.material = LegacyMaterial(materials, object.source);
          RequestMaterial(object);
        }
        if (object.failed || object.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
          continue;
        try
        {
          const auto& resolved = object.future.get();
          materialBuffer = resolved.buffer;
          offsets[i] = static_cast<std::uint32_t>(resolved.offset / Graph::MaterialGpuLayout::slotBytes);
        }
        catch (const std::exception&)
        {
          object.failed = true;
        }
      }
      if (!materialBuffer)
        continue;

      Write(binding.offsets, std::as_bytes(std::span(offsets)));
      const std::array writes{
          DescriptorWrite{.binding = 0, .resource = DescriptorBufferInfo{camera.buffer}},
          DescriptorWrite{.binding = 1, .resource = DescriptorBufferInfo{buffer(page.instances)}},
          DescriptorWrite{.binding = 2, .resource = DescriptorBufferInfo{buffer(page.transforms)}},
          DescriptorWrite{.binding = 3, .resource = DescriptorBufferInfo{materialBuffer}},
          DescriptorWrite{.binding = 5, .resource = DescriptorBufferInfo{binding.offsets}}};
      m_device.UpdateDescriptorSet(binding.set, writes);
      GraphicsPipelineHandle bound{};
      BufferHandle boundVertices{}, boundIndices{};
      for (std::uint32_t i = 0; i < page.draws.size(); ++i)
      {
        if (offsets[i] == UINT32_MAX)
          continue;
        const auto& object = m_objects[pageStart + i];
        if (bound != object.pipeline->handle)
        {
          bound = object.pipeline->handle;
          commands.BindPipeline(bound);
          boundVertices = {};
          boundIndices = {};
          commands.BindDescriptorSet(0, binding.set);
          commands.BindDescriptorSet(1, m_resolver->GetTable().GetNativeTable().GetSet());
        }
        const auto& draw = page.draws[i];
        const auto* mesh = MeshPage::Draw::TryGet(draw.geometry);
        if (draw.geometry.valid() && !mesh)
          continue;
        const auto vertexBuffer = mesh ? mesh->vertices : buffer(page.vertices);
        const auto indexBuffer = mesh ? mesh->indices : buffer(page.indices);
        if (boundVertices != vertexBuffer)
        {
          commands.BindVertexBuffer(vertexBuffer, sizeof(MeshPage::Vertex));
          boundVertices = vertexBuffer;
        }
        if (boundIndices != indexBuffer)
        {
          commands.BindIndexBuffer(indexBuffer);
          boundIndices = indexBuffer;
        }
        commands.SetDrawIndex(i);
        commands.DrawIndexedRange(mesh ? mesh->indexCount : draw.indexCount, mesh ? 0 : draw.firstIndex, 0);
      }
    }
  }

private:
  BufferHandle CreateUniform(std::size_t size)
  {
    return m_device.CreateBuffer({.size = size, .usage = BufferUsage::Uniform,
        .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
  }

  void Write(BufferHandle buffer, std::span<const std::byte> data)
  {
    auto mapped = m_device.MapMemory(buffer);
    std::memcpy(mapped.data(), data.data(), data.size());
    m_device.FlushMappedMemoryRange(buffer, 0, data.size());
    m_device.UnmapMemory(buffer);
  }

  MaterialHandle LegacyMaterial(const Graph::MaterialSystem& materials, const MaterialHandle& source)
  {
    const auto id = source.GetID();
    const auto revision = source.GetRevision();
    if (const auto existing = m_legacy.find(id);
        existing != m_legacy.end() && existing->second.first == revision)
      return existing->second.second;

    const auto legacy = LegacyAsset(source);
    const auto factor = legacy.baseColorFactor;
    auto material = materials.CreateMaterialInstance(
        "lighthouse.unlit.standard", {{"Color", Vec3(factor)}, {"Opacity", factor.a}});
    if (const auto texture = BaseColorTexture(source))
    {
      auto coordinates = source.GetTextureCoordinates("baseColor");
      if (!coordinates && legacy.baseColorTexture)
        coordinates = MaterialTextureCoordinates{.channel = legacy.baseColorTexture->texCoord};
      material.SetTexture("baseColor", texture, coordinates);
    }
    return m_legacy.insert_or_assign(id, std::pair(revision, std::move(material))).first->second.second;
  }

  const Pipeline& GetPipeline(const Graph::MaterialSystem& materials,
                             const std::shared_ptr<const Graph::Material>& graph, std::string_view shader)
  {
    if (const auto found = m_pipelines.find(graph); found != m_pipelines.end())
      return *found->second;
    auto module = materials.Compile(*graph);
    if (module.domain != "lighthouse.surface" || module.shadingType != "lighthouse.unlit")
      throw std::invalid_argument("Unlit render feature requires a Surface Unlit material");
    std::string source = "import lighthouse_surface;\nimport " + module.evaluation.name +
        ";\n#define LIGHTHOUSE_GRAPH_FRAGMENT\n";
    source += R"(
[[vk::binding(3, 0)]] StructuredBuffer<uint4> materialStorage;
[[vk::binding(5, 0)]] StructuredBuffer<uint> materialOffsets;
[[vk::binding(0, 1)]] Texture2D<float4> materialImages[];
[[vk::binding(1, 1)]] SamplerState materialSamplers[];

struct UnlitMaterialResources : IMaterialGpuResources
{
    uint4 ReadSlot(uint index) { return materialStorage[index]; }
    float4 SampleTexture(uint2 reference, float2 uv)
    {
        return materialImages[NonUniformResourceIndex(reference.x)]
            .Sample(materialSamplers[NonUniformResourceIndex(reference.y)], uv);
    }
}
)";
    source += shader;
    module.dependencies.push_back(std::move(module.evaluation));

    auto pipeline = std::make_unique<Pipeline>(m_device);
    pipeline->fragment = m_device.CreateShaderModule(Extended::CompileSlang(
        {"unlit_material", std::move(source)}, ShaderStage::Fragment, "GraphPS", module.dependencies));
    pipeline->layout = m_device.CreatePipelineLayout(
        {.sets = {m_setLayout, m_resolver->GetTable().GetNativeTable().GetLayout()}, .drawIndex = true});
    pipeline->handle = m_device.CreatePipeline({.vertexShader = m_vertex, .fragmentShader = pipeline->fragment,
        .vertexLayout = {.bindings = {{.stride = sizeof(MeshPage::Vertex)}}, .attributes = {
            {.location = 0, .format = VertexFormat::Float3, .offset = offsetof(MeshPage::Vertex, position)},
            {.location = 1, .format = VertexFormat::Float2, .offset = offsetof(MeshPage::Vertex, uv)},
            {.location = 2, .format = VertexFormat::Float4, .offset = offsetof(MeshPage::Vertex, textureUV)}}},
        .topology = PrimitiveTopology::TriangleList, .colorFormats = {colorFormat}, .depthFormat = depthFormat,
        .layout = pipeline->layout, .depthStencil = {.depthTest = true, .depthWrite = true}});
    if (!pipeline->handle)
      throw std::runtime_error("Unlit pipeline creation failed");
    return *m_pipelines.emplace(graph, std::move(pipeline)).first->second;
  }

  struct Object
  {
    MaterialHandle source, material;
    std::shared_ptr<const Graph::MaterialInstance> instance;
    const Pipeline* pipeline{};
    std::shared_future<ResolvedMaterial> future;
    std::uint64_t revision{};
    bool failed{};
  };

  void RequestMaterial(Object& object)
  {
    object.future = m_resolver->Resolve(object.material);
    object.revision = object.source.GetRevision();
    object.failed = false;
  }

  struct Binding
  {
    DescriptorSetHandle set{};
    BufferHandle offsets{};
  };
  struct Camera
  {
    BufferHandle buffer{};
    std::vector<Binding> pages;
  };

  IRenderDevice& m_device;
  std::shared_ptr<ResourceResolver> m_resolver;
  DescriptorSetLayoutHandle m_setLayout{};
  ShaderModuleHandle m_vertex{};
  std::map<std::uint64_t, std::pair<std::uint64_t, MaterialHandle>> m_legacy;
  std::vector<Object> m_objects;
  std::vector<Camera> m_cameras;
  std::map<std::shared_ptr<const Graph::Material>, std::unique_ptr<Pipeline>, std::owner_less<void>> m_pipelines;
};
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
  RenderFeatureResult result;
  auto& colors = result.outputs[ColorOutput];
  auto pages = GetSceneProvider().BuildGraph({context.graph});
  std::erase_if(pages, [](const MeshPage& page) { return page.draws.empty(); });
  auto resolver = ResourceResolver::Acquire(context.device);
  const auto uploads = resolver->BuildUploadGraph(context.graph);
  auto draw = std::make_shared<UnlitDraw>(context.device, std::move(resolver));
  draw->Initialize(*m_materials, pages, context.family.views.size());
  for (std::size_t i = 0; i < context.family.views.size(); ++i)
  {
    const auto& view = context.family.views[i];
    const auto size = view.resolution;
    struct Pass
    {
      RenderGraphResource color, depth;
      std::vector<MeshPage> pages;
    };
    const auto& pass = context.graph.AddPass<Pass>("Unlit",
        [size, &pages, uploads](RenderGraph::Builder& builder, Pass& data)
        {
          builder.Read(uploads);
          data.pages = pages;
          for (auto& page : data.pages)
          {
            if (page.geometryUploads != kInvalidGraphResource)
              builder.Read(page.geometryUploads);
            if (page.vertices != kInvalidGraphResource)
              page.vertices = builder.Read(page.vertices);
            if (page.indices != kInvalidGraphResource)
              page.indices = builder.Read(page.indices);
            page.instances = builder.Read(page.instances);
            page.transforms = builder.Read(page.transforms);
          }
          data.color = builder.Write(builder.Create<RenderGraphImage>("Unlit color",
              {size.x, size.y, colorFormat,
               ImageUsage::Sampled | ImageUsage::ColorAttachment | ImageUsage::TransferSource}));
          data.depth = builder.Write(builder.Create<RenderGraphImage>("Unlit depth",
              {size.x, size.y, depthFormat, ImageUsage::DepthAttachment}));
        },
        [draw, materials = m_materials, frame = context.frame, size, i](const Pass& data, FrameGraphPassResources& resources,
                                               RenderGraphExecutePassContext& execute)
        {
          auto& commands = *execute.commandList;
          commands.BeginRendering({
              .colorAttachment = resources.get<RenderGraphImage>(data.color).viewHandle,
              .depthAttachment = resources.get<RenderGraphImage>(data.depth).viewHandle,
              .clearColor = true, .clearColorValue = {0.025f, 0.025f, 0.025f}, .clearDepth = true,
              .width = size.x, .height = size.y});
          if (frame->active)
            draw->Draw(commands, resources, data.pages, i, frame->views[i].ViewProjection(), *materials);
          commands.EndRendering();
        });
    colors.push_back({.view = view.id, .image = pass.color, .viewport = {0, 0, size.x, size.y},
                      .format = colorFormat, .encoding = RenderColorEncoding::SRGB});
  }
  return result;
}
} // namespace Lighthouse
