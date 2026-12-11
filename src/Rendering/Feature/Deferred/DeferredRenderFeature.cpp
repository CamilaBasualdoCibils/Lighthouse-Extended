#include <Lighthouse/Extended/Rendering/Feature/Deferred/DeferredRenderFeature.hpp>

#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include <Lighthouse/Extended/Rendering/Resources/BindlessResourceTable.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp>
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
constexpr auto depthFormat = ImageFormat::Depth24Stencil8;
constexpr std::array gbufferFormats{ImageFormat::RGBA32f, ImageFormat::RGBA16f,
    ImageFormat::RGBA32f, ImageFormat::RGBA32f, ImageFormat::RGBA16f};
constexpr std::array gbufferNames{"World position", "World normal",
    "Material parameters 0", "Material parameters 1", "Emission and opacity"};
using GBuffer = std::array<RenderGraphResource, gbufferFormats.size()>;

struct CameraData
{
  Mat4 viewProjection;
  Vec4 position;
};

static_assert(sizeof(CameraData) == 80);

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
  std::uint32_t stencil{};
  ShaderModuleHandle fragment{};
  PipelineLayoutHandle layout{};
  GraphicsPipelineHandle handle{};
};

class DeferredDraw
{
public:
  DeferredDraw(IRenderDevice& device, std::shared_ptr<BasicSceneProvider> provider)
      : m_device(device), m_provider(std::move(provider)) {}
  ~DeferredDraw()
  {
    for (auto& camera : m_cameras)
    {
      for (auto& draw : camera.pages)
      {
        if (draw.set) m_device.DestroyDescriptorSet(draw.set);
        if (draw.offsets) m_device.DestroyBuffer(draw.offsets);
      }
      if (camera.lightingSet) m_device.DestroyDescriptorSet(camera.lightingSet);
      if (camera.buffer) m_device.DestroyBuffer(camera.buffer);
    }
    m_pipelines.clear();
    m_models.clear();
    if (m_lightingLayout) m_device.DestroyDescriptorSetLayout(m_lightingLayout);
    if (m_sampler) m_device.DestroySampler(m_sampler);
    if (m_fullscreen) m_device.DestroyModule(m_fullscreen);
    if (m_setLayout) m_device.DestroyDescriptorSetLayout(m_setLayout);
    if (m_vertex) m_device.DestroyModule(m_vertex);
  }

  void Initialize(const Graph::MaterialSystem& materials, std::span<const MeshPage> pages,
                  std::uint32_t lightCount, std::size_t viewCount)
  {
    if (viewCount == 0)
      return;
    DescriptorSetLayoutDesc bindings{.bindings = {
        {.binding = 0, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Vertex | ShaderStageFlags::Fragment},
        {.binding = 1, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 2, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 3, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Fragment},
        {.binding = 5, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Fragment}}};
    m_setLayout = m_device.CreateDescriptorSetLayout(bindings);
    const Extended::SlangSource shader{"deferred_scene", ExtendedEmbedded::ReadText("forward/Scene.slang")};
    const Extended::SlangSource lighting{"deferred_lighting", ExtendedEmbedded::ReadText("deferred/Lighting.slang")};
    m_fullscreen = m_device.CreateShaderModule(Extended::CompileSlang(lighting, ShaderStage::Vertex, "FullscreenVS"));
    m_sampler = m_device.CreateSampler({.minification = SamplerFilter::Nearest,
                                        .magnification = SamplerFilter::Nearest});
    DescriptorSetLayoutDesc lightingBindings{.bindings = {
        {.binding = 0, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Fragment}}};
    for (std::uint32_t binding = 1; binding <= gbufferFormats.size(); ++binding)
      lightingBindings.bindings.push_back({.binding = binding, .type = DescriptorType::CombinedImageSampler,
                                          .stages = ShaderStageFlags::Fragment});
    if (lightCount)
      lightingBindings.bindings.push_back({.binding = 6, .type = DescriptorType::UniformBuffer,
                                          .stages = ShaderStageFlags::Fragment});
    m_lightingLayout = m_device.CreateDescriptorSetLayout(lightingBindings);
    for (const auto& page : pages)
      for (const auto& draw : page.draws)
      {
        auto& object = m_objects.emplace_back();
        auto instance = draw.material.GetGraphInstance();
        const bool lit = instance && instance->GetMaterial()->shadingType == "lighthouse.lit";
        if (!lit)
        {
          if (draw.unlitPreparationError)
            std::rethrow_exception(draw.unlitPreparationError);
          instance = draw.unlitMaterial.GetGraphInstance();
        }
        if (!instance)
          continue;
        if (!m_vertex)
          m_vertex = m_device.CreateShaderModule(Extended::CompileSlang(shader, ShaderStage::Vertex, "ForwardVS"));
        object.pipeline = &GetPipeline(materials, instance->GetMaterial(), shader.source, lighting.source, lightCount);
        object.future = lit ? draw.preparedMaterial : draw.preparedUnlitMaterial;
      }
    if (!m_vertex)
      return;

    m_cameras.resize(viewCount);
    for (auto& camera : m_cameras)
    {
      camera.buffer = CreateUniform(sizeof(CameraData));
      camera.lightingSet = m_device.CreateDescriptorSet({m_lightingLayout});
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

  void DrawGeometry(IRenderCommandList& commands, FrameGraphPassResources& resources,
                    std::span<const MeshPage> pages,
            std::size_t view, const RenderViewData& cameraView)
  {
    if (m_cameras.empty())
      return;
    auto& camera = m_cameras.at(view);
    const CameraData cameraData{cameraView.ViewProjection(), Vec4(cameraView.cameraPosition, 0)};
    Write(camera.buffer, std::as_bytes(std::span(&cameraData, 1)));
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
        if (!object.future || object.future->wait_for(std::chrono::seconds(0)) != std::future_status::ready)
          continue;
        try
        {
          const auto& resolved = object.future->get();
          materialBuffer = resolved.buffer;
          offsets[i] = static_cast<std::uint32_t>(resolved.offset / Graph::MaterialGpuLayout::slotBytes);
        }
        catch (const std::exception&)
        {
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
          commands.SetStencilReference(object.pipeline->stencil);
          boundVertices = {};
          boundIndices = {};
          commands.BindDescriptorSet(0, binding.set);
          commands.BindDescriptorSet(1, m_provider->GetTable().GetNativeTable().GetSet());
        }
        const auto& draw = page.draws[i];
        const auto* mesh = MeshPage::Draw::TryGet(draw.geometry);
        if (!mesh)
          continue;
        const auto vertexBuffer = mesh->vertices;
        const auto indexBuffer = mesh->indices;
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
        commands.DrawIndexedRange(mesh->indexCount, 0, 0);
      }
    }
  }

  void BindLightingInputs(FrameGraphPassResources& resources,
                    const GBuffer& gbuffer, RenderGraphResource lights, std::size_t view)
  {
    if (m_models.empty())
      return;
    const auto& camera = m_cameras.at(view);
    std::vector<DescriptorWrite> writes{{.binding = 0, .resource = DescriptorBufferInfo{camera.buffer}}};
    for (std::uint32_t i = 0; i < gbuffer.size(); ++i)
    {
      const auto& image = resources.get<RenderGraphImage>(gbuffer[i]);
      writes.push_back({.binding = i + 1, .resource = DescriptorImageInfo{image.viewHandle, m_sampler}});
    }
    if (lights != kInvalidGraphResource)
      writes.push_back({.binding = 6,
          .resource = DescriptorBufferInfo{resources.get<ImportedRenderGraphBuffer>(lights).handle}});
    m_device.UpdateDescriptorSet(camera.lightingSet, writes);
  }

  void Shade(IRenderCommandList& commands, std::size_t view)
  {
    for (const auto& entry : m_models)
    {
      const auto& pipeline = *entry.second;
      commands.BindPipeline(pipeline.handle);
      commands.BindDescriptorSet(0, m_cameras.at(view).lightingSet);
      commands.SetStencilReference(pipeline.stencil);
      commands.Draw(PrimitiveTopology::TriangleList, 3, 0);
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

  const Pipeline& GetPipeline(const Graph::MaterialSystem& materials,
                             const std::shared_ptr<const Graph::Material>& graph, std::string_view vertexSource,
                             std::string_view lightingSource, std::size_t lightCount)
  {
    if (const auto found = m_pipelines.find(graph); found != m_pipelines.end())
      return *found->second;
    auto module = materials.Compile(*graph);
    const auto& model = materials.GetShadingModel(module.shadingModel);
    const bool lit = module.shadingType == "lighthouse.lit";
    auto found = m_models.find(model.id);
    if (found == m_models.end())
    {
      if (m_models.size() == 255)
        throw std::runtime_error("Deferred rendering supports up to 255 shading models per scene");
      auto lighting = std::make_unique<Pipeline>(m_device);
      // Stencil zero is the cleared background.
      lighting->stencil = static_cast<std::uint32_t>(m_models.size() + 1);
      std::string source = "#define LIGHTHOUSE_DEFERRED_FRAGMENT\n";
      if (lit)
        source += "import lighthouse_surface_lit;\nimport " + model.implementation.name +
            ";\n#define LIGHTHOUSE_DEFERRED_LIT\n#define LIGHTHOUSE_DEFERRED_LIGHT_COUNT " +
            std::to_string(lightCount) + "\n#define LIGHTHOUSE_DEFERRED_LIGHT_REGISTERS " +
            std::to_string(4 * lightCount) + "\n";
      source += lightingSource;
      lighting->fragment = m_device.CreateShaderModule(Extended::CompileSlang(
          {"deferred_lighting_fragment", std::move(source)}, ShaderStage::Fragment, "LightingPS", module.dependencies));
      lighting->layout = m_device.CreatePipelineLayout({.sets = {m_lightingLayout}});
      lighting->handle = m_device.CreatePipeline({.vertexShader = m_fullscreen, .fragmentShader = lighting->fragment,
          .colorFormats = {colorFormat}, .depthFormat = depthFormat, .stencilFormat = depthFormat,
          .layout = lighting->layout, .depthStencil = {.stencil = StencilMode::Equal}});
      if (!lighting->handle)
        throw std::runtime_error("Deferred lighting pipeline creation failed");
      found = m_models.emplace(model.id, std::move(lighting)).first;
    }

    std::string source = "import lighthouse_surface;\nimport " + module.evaluation.name + ";\n";
    if (lit)
      source += "#define LIGHTHOUSE_DEFERRED_LIT\n";
    const auto normal = module.textureParameters.find("normalTexture");
    if (normal != module.textureParameters.end())
      source += "#define LIGHTHOUSE_DEFERRED_NORMAL_SLOT " +
          std::to_string(module.GetGpuLayout().TextureSlot(std::distance(module.textureParameters.begin(), normal))) + "\n";
    source += vertexSource;
    source += ExtendedEmbedded::ReadText("deferred/Geometry.slang");
    module.dependencies.push_back(std::move(module.evaluation));

    auto pipeline = std::make_unique<Pipeline>(m_device);
    pipeline->stencil = found->second->stencil;
    pipeline->fragment = m_device.CreateShaderModule(Extended::CompileSlang(
        {"deferred_material", std::move(source)}, ShaderStage::Fragment, "GeometryPS", module.dependencies));
    pipeline->layout = m_device.CreatePipelineLayout(
        {.sets = {m_setLayout, m_provider->GetTable().GetNativeTable().GetLayout()}, .drawIndex = true});
    pipeline->handle = m_device.CreatePipeline({.vertexShader = m_vertex, .fragmentShader = pipeline->fragment,
        .vertexLayout = {.bindings = {{.stride = sizeof(MeshPage::Vertex)}}, .attributes = {
            {.location = 0, .format = VertexFormat::Float3, .offset = offsetof(MeshPage::Vertex, position)},
            {.location = 1, .format = VertexFormat::Float2, .offset = offsetof(MeshPage::Vertex, uv)},
            {.location = 2, .format = VertexFormat::Float3, .offset = offsetof(MeshPage::Vertex, normal)},
            {.location = 3, .format = VertexFormat::Float4, .offset = offsetof(MeshPage::Vertex, textureUV)}}},
        .topology = PrimitiveTopology::TriangleList, .colorFormats = {gbufferFormats.begin(), gbufferFormats.end()},
        .depthFormat = depthFormat, .stencilFormat = depthFormat, .layout = pipeline->layout,
        .depthStencil = {.depthTest = true, .depthWrite = true, .stencil = StencilMode::Write}});
    if (!pipeline->handle)
      throw std::runtime_error("Deferred geometry pipeline creation failed");
    return *m_pipelines.emplace(graph, std::move(pipeline)).first->second;
  }

  struct Object
  {
    const Pipeline* pipeline{};
    std::shared_ptr<std::shared_future<ResolvedMaterial>> future;
  };


  struct Binding
  {
    DescriptorSetHandle set{};
    BufferHandle offsets{};
  };
  struct Camera
  {
    BufferHandle buffer{};
    DescriptorSetHandle lightingSet{};
    std::vector<Binding> pages;
  };

  IRenderDevice& m_device;
  std::shared_ptr<BasicSceneProvider> m_provider;
  DescriptorSetLayoutHandle m_setLayout{};
  ShaderModuleHandle m_vertex{}, m_fullscreen{};
  DescriptorSetLayoutHandle m_lightingLayout{};
  SamplerHandle m_sampler{};
  std::map<std::string, std::unique_ptr<Pipeline>> m_models;
  std::vector<Object> m_objects;
  std::vector<Camera> m_cameras;
  std::map<std::shared_ptr<const Graph::Material>, std::unique_ptr<Pipeline>, std::owner_less<void>> m_pipelines;
};
} // namespace


RenderFeatureResult DeferredRenderFeature::BuildGraph(RenderFeatureBuildContext& context)
{
  auto provider = std::dynamic_pointer_cast<BasicSceneProvider>(context.provider);
  if (!provider)
    throw std::invalid_argument("Deferred rendering requires BasicSceneProvider");
  const auto& pages = provider->Meshes();
  const auto& lights = provider->Lights();
  const auto uploads = provider->Uploads();
  auto draw = std::make_shared<DeferredDraw>(context.device, provider);
  draw->Initialize(provider->Materials(), pages, lights.count, context.frame->views.size());

  RenderFeatureResult result;
  auto& colors = result.outputs[ColorOutput];
  for (std::size_t i = 0; i < context.frame->views.size(); ++i)
  {
    const auto& view = context.frame->views[i];
    const auto size = view.resolution;
    struct GeometryPass
    {
      GBuffer gbuffer;
      RenderGraphResource depth;
      std::vector<MeshPage> pages;
    };
    const auto& geometry = context.graph.AddPass<GeometryPass>("Deferred geometry",
        [&](RenderGraph::Builder& builder, GeometryPass& data)
        {
          builder.Read(uploads);
          data.pages = pages;
          for (auto& page : data.pages)
          {
            page.instances = builder.Read(page.instances);
            page.transforms = builder.Read(page.transforms);
          }
          for (std::size_t target = 0; target < data.gbuffer.size(); ++target)
            data.gbuffer[target] = builder.Write(builder.Create<RenderGraphImage>(gbufferNames[target],
                {size.x, size.y, gbufferFormats[target], ImageUsage::Sampled | ImageUsage::ColorAttachment}));
          data.depth = builder.Write(builder.Create<RenderGraphImage>("Deferred depth and shading-model stencil",
              {size.x, size.y, depthFormat, ImageUsage::DepthStencilAttachment}));
        },
        [draw, frame = context.frame, size, i](const GeometryPass& data, FrameGraphPassResources& resources,
                                              RenderGraphExecutePassContext& execute)
        {
          auto& commands = *execute.commandList;
          const auto depth = resources.get<RenderGraphImage>(data.depth).viewHandle;
          RenderPassDesc pass{.depthAttachment = depth, .clearColor = true, .clearDepth = true,
              .width = size.x, .height = size.y, .stencilAttachment = depth};
          for (const auto target : data.gbuffer)
            pass.colorAttachments.push_back(resources.get<RenderGraphImage>(target).viewHandle);
          commands.BeginRendering(pass);
          if (frame->active)
            draw->DrawGeometry(commands, resources, data.pages, i, frame->views[i]);
          commands.EndRendering();
        });

    struct LightingPass
    {
      GBuffer gbuffer;
      RenderGraphResource color, depth, lights;
    };
    const auto& lighting = context.graph.AddPass<LightingPass>("Deferred fullscreen lighting",
        [&](RenderGraph::Builder& builder, LightingPass& data)
        {
          for (std::size_t target = 0; target < data.gbuffer.size(); ++target)
            data.gbuffer[target] = builder.Read(geometry.gbuffer[target]);
          data.depth = builder.Read(geometry.depth);
          data.lights = lights.count ? builder.Read(lights.buffer) : kInvalidGraphResource;
          data.color = builder.Write(builder.Create<RenderGraphImage>("Deferred color",
              {size.x, size.y, colorFormat,
               ImageUsage::Sampled | ImageUsage::ColorAttachment | ImageUsage::TransferSource}));
        },
        [draw, frame = context.frame, size, i](const LightingPass& data, FrameGraphPassResources& resources,
                                              RenderGraphExecutePassContext& execute)
        {
          auto& commands = *execute.commandList;
          auto& depth = resources.get<RenderGraphImage>(data.depth);
          if (frame->active)
            draw->BindLightingInputs(resources, data.gbuffer, data.lights, i);
          TransitionImage(commands, depth.handle, depth.layout, ImageLayout::DepthStencilReadOnly, depth.subresource);
          commands.BeginRendering({.colorAttachment = resources.get<RenderGraphImage>(data.color).viewHandle,
              .depthAttachment = depth.viewHandle, .clearColor = true, .width = size.x, .height = size.y,
              .depthReadOnly = true, .stencilAttachment = depth.viewHandle,
              .depthLayout = ImageLayout::DepthStencilReadOnly, .stencilLayout = ImageLayout::DepthStencilReadOnly});
          if (frame->active)
            draw->Shade(commands, i);
          commands.EndRendering();
        });
    colors.push_back({.view = view.id, .image = lighting.color, .viewport = {0, 0, size.x, size.y},
                      .format = colorFormat, .encoding = RenderColorEncoding::SRGB});
  }
  return result;
}
}
