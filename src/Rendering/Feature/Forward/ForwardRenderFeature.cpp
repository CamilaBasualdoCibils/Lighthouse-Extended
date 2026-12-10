#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>

#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include "../../MaterialTextureBindings.hpp"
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

struct CameraData
{
  Mat4 viewProjection;
  Vec4 position;
};

static_assert(sizeof(CameraData) == 80);

std::vector<Vec4> PackParameters(const Graph::MaterialInstance& instance)
{
  std::vector<Vec4> values;
  for (const auto& [name, parameter] : instance.GetMaterial()->parameters)
    values.push_back(std::visit([](const auto& value) -> Vec4
    {
      using T = std::decay_t<decltype(value)>;
      if constexpr (std::is_same_v<T, float>)
        return {value, 0, 0, 0};
      else if constexpr (std::is_same_v<T, Vec2>)
        return {value, 0, 0};
      else if constexpr (std::is_same_v<T, Vec3>)
        return {value, 0};
      else
        return value;
    }, instance.Get(name)));
  if (values.empty())
    values.emplace_back(0.0f);
  return values;
}

struct Pipeline
{
  explicit Pipeline(IRenderDevice& device) : device(device) {}
  ~Pipeline()
  {
    if (handle) device.DestroyPipeline(handle);
    if (layout) device.DestroyPipelineLayout(layout);
    if (setLayout) device.DestroyDescriptorSetLayout(setLayout);
    if (fragment) device.DestroyModule(fragment);
  }

  IRenderDevice& device;
  ShaderModuleHandle fragment{};
  DescriptorSetLayoutHandle setLayout{};
  PipelineLayoutHandle layout{};
  GraphicsPipelineHandle handle{};
};

class ForwardDraw
{
public:
  explicit ForwardDraw(IRenderDevice& device) : m_device(device), m_textures(device) {}
  ~ForwardDraw()
  {
    for (auto& camera : m_cameras)
    {
      for (auto& draw : camera.draws)
      {
        if (draw.set) m_device.DestroyDescriptorSet(draw.set);
        if (draw.parameters) m_device.DestroyBuffer(draw.parameters);
      }
      if (camera.buffer) m_device.DestroyBuffer(camera.buffer);
    }
    m_pipelines.clear();
    if (m_vertex) m_device.DestroyModule(m_vertex);
  }

  void Initialize(const Graph::MaterialSystem& materials, std::span<const MeshPage> pages,
                  std::uint32_t lightCount, std::size_t viewCount)
  {
    if (viewCount == 0)
      return;
    const Extended::SlangSource shader{"forward_scene", ExtendedEmbedded::ReadText("forward/Scene.slang")};
    for (const auto& page : pages)
      for (const auto& draw : page.draws)
      {
        auto& object = m_objects.emplace_back();
        object.material = draw.material;
        object.instance = draw.material.GetGraphInstance();
        if (!object.instance || object.instance->GetMaterial()->shadingType != "lighthouse.lit")
          continue;
        if (!m_vertex)
          m_vertex = m_device.CreateShaderModule(Extended::CompileSlang(shader, ShaderStage::Vertex, "ForwardVS"));
        object.pipeline = &GetPipeline(materials, object.instance->GetMaterial(), shader.source, lightCount);
      }
    if (!m_vertex)
      return;

    m_cameras.resize(viewCount);
    for (auto& camera : m_cameras)
    {
      camera.buffer = CreateUniform(sizeof(CameraData));
      camera.draws.resize(m_objects.size());
      for (std::size_t i = 0; i < m_objects.size(); ++i)
      {
        const auto& object = m_objects[i];
        if (!object.pipeline)
          continue;
        auto& draw = camera.draws[i];
        auto values = PackParameters(*object.instance);
        MaterialTextureBindings::AppendCoordinates(values, object.material);
        draw.parameters = CreateUniform(values.size() * sizeof(Vec4));
        draw.set = m_device.CreateDescriptorSet({object.pipeline->setLayout});
        m_textures.Bind(draw.set, object.material);
      }
    }
  }

  void Draw(IRenderCommandList& commands, FrameGraphPassResources& resources,
            std::span<const MeshPage> pages, RenderGraphResource lights,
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
    for (const auto& page : pages)
    {
      GraphicsPipelineHandle bound{};
      for (std::uint32_t i = 0; i < page.draws.size(); ++i, ++objectIndex)
      {
        const auto& object = m_objects[objectIndex];
        if (!object.pipeline)
          continue;
        auto& binding = camera.draws[objectIndex];
        const auto& draw = page.draws[i];
        if (binding.revision != draw.material.GetRevision())
        {
          auto values = PackParameters(*object.instance);
          MaterialTextureBindings::AppendCoordinates(values, object.material);
          m_textures.Bind(binding.set, object.material);
          Write(binding.parameters, std::as_bytes(std::span(values)));
          binding.revision = draw.material.GetRevision();
        }
        const std::array writes{
            DescriptorWrite{.binding = 0, .resource = DescriptorBufferInfo{camera.buffer}},
            DescriptorWrite{.binding = 1, .resource = DescriptorBufferInfo{buffer(page.instances)}},
            DescriptorWrite{.binding = 2, .resource = DescriptorBufferInfo{buffer(page.transforms)}},
            DescriptorWrite{.binding = 3, .resource = DescriptorBufferInfo{binding.parameters}}};
        m_device.UpdateDescriptorSet(binding.set, writes);
        if (lights != kInvalidGraphResource)
        {
          const DescriptorWrite lightBuffer{.binding = 4, .resource = DescriptorBufferInfo{buffer(lights)}};
          m_device.UpdateDescriptorSet(binding.set, std::span(&lightBuffer, 1));
        }
        if (bound != object.pipeline->handle)
        {
          bound = object.pipeline->handle;
          commands.BindPipeline(bound);
          commands.BindVertexBuffer(buffer(page.vertices), sizeof(MeshPage::Vertex));
          commands.BindIndexBuffer(buffer(page.indices));
        }
        commands.BindDescriptorSet(0, binding.set);
        commands.SetDrawIndex(i);
        commands.DrawIndexedRange(draw.indexCount, draw.firstIndex, 0);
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

  const Pipeline& GetPipeline(const Graph::MaterialSystem& materials,
                             const std::shared_ptr<const Graph::Material>& graph, std::string_view shader,
                             std::size_t lightCount)
  {
    if (const auto found = m_pipelines.find(graph); found != m_pipelines.end())
      return *found->second;
    auto module = materials.Compile(*graph);
    const auto& model = materials.GetShadingModel(module.shadingModel);
    std::string source = "import lighthouse_surface;\nimport lighthouse_surface_lit;\nimport " +
        module.evaluation.name + ";\nimport " + model.implementation.name + ";\n"
        "#define LIGHTHOUSE_FORWARD_FRAGMENT\n#define LIGHTHOUSE_FORWARD_LIGHT_COUNT " +
        std::to_string(lightCount) + "\n#define LIGHTHOUSE_FORWARD_LIGHT_REGISTERS " +
        std::to_string(4 * lightCount) + "\n"
        + MaterialTextureBindings::Samplers(module.textureParameters) +
        "struct ForwardParameters { float4 values[" +
        std::to_string(std::max<std::size_t>(1, module.parameters.size()) + 2 * module.textureParameters.size()) +
        "]; };\n[[vk::binding(3, 0)]] ConstantBuffer<ForwardParameters> parameters;\n"
        "MaterialParameters LoadParameters(float4 textureUV) { MaterialParameters value;\n";
    constexpr std::string_view swizzles[] = {".x", ".xy", ".xyz", ""};
    std::size_t slot = 0;
    for (const auto& [name, parameter] : module.parameters)
      source += "value." + name + " = parameters.values[" + std::to_string(slot++) + "]" +
          std::string(swizzles[static_cast<std::size_t>(parameter.type)]) + ";\n";
    source += MaterialTextureBindings::LoadSamples(module.textureParameters, std::max<std::size_t>(1, slot));
    source += "return value; }\n";
    source += "float2 NormalCoordinates(float4 textureUV) {\n";
    slot = std::max<std::size_t>(1, slot);
    for (const auto& [name, parameter] : module.textureParameters)
    {
      if (name == "normalTexture")
      {
        source += "float4 row = parameters.values[" + std::to_string(slot) + "];\n"
            "float4 col = parameters.values[" + std::to_string(slot + 1) + "];\n"
            "return TransformMaterialUV(textureUV, row, col); }\n";
        break;
      }
      slot += 2;
    }
    if (!module.textureParameters.contains("normalTexture"))
      source += "return textureUV.xy; }\n";
    source += shader;
    module.dependencies.push_back(std::move(module.evaluation));

    auto pipeline = std::make_unique<Pipeline>(m_device);
    pipeline->fragment = m_device.CreateShaderModule(Extended::CompileSlang(
        {"forward_material", std::move(source)}, ShaderStage::Fragment, "ForwardPS", module.dependencies));
    DescriptorSetLayoutDesc bindings{.bindings = {
        {.binding = 0, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Vertex | ShaderStageFlags::Fragment},
        {.binding = 1, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 2, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 3, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Fragment}}};
    if (lightCount)
      bindings.bindings.push_back({
          .binding = 4, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Fragment});
    MaterialTextureBindings::DeclareLayout(bindings, module.textureParameters);
    pipeline->setLayout = m_device.CreateDescriptorSetLayout(bindings);
    pipeline->layout = m_device.CreatePipelineLayout({.sets = {pipeline->setLayout}, .drawIndex = true});
    pipeline->handle = m_device.CreatePipeline({.vertexShader = m_vertex, .fragmentShader = pipeline->fragment,
        .vertexLayout = {.bindings = {{.stride = sizeof(MeshPage::Vertex)}}, .attributes = {
            {.location = 0, .format = VertexFormat::Float3, .offset = offsetof(MeshPage::Vertex, position)},
            {.location = 1, .format = VertexFormat::Float2, .offset = offsetof(MeshPage::Vertex, uv)},
            {.location = 2, .format = VertexFormat::Float3, .offset = offsetof(MeshPage::Vertex, normal)},
            {.location = 3, .format = VertexFormat::Float4, .offset = offsetof(MeshPage::Vertex, textureUV)}}},
        .topology = PrimitiveTopology::TriangleList, .colorFormats = {colorFormat}, .depthFormat = depthFormat,
        .layout = pipeline->layout, .depthStencil = {.depthTest = true, .depthWrite = true}});
    if (!pipeline->handle)
      throw std::runtime_error("Forward pipeline creation failed");
    return *m_pipelines.emplace(graph, std::move(pipeline)).first->second;
  }

  struct Object
  {
    MaterialHandle material;
    std::shared_ptr<const Graph::MaterialInstance> instance;
    const Pipeline* pipeline{};
  };
  struct Binding
  {
    DescriptorSetHandle set{};
    BufferHandle parameters{};
    std::uint64_t revision{};
  };
  struct Camera
  {
    BufferHandle buffer{};
    std::vector<Binding> draws;
  };

  IRenderDevice& m_device;
  MaterialTextureBindings m_textures;
  ShaderModuleHandle m_vertex{};
  std::vector<Object> m_objects;
  std::vector<Camera> m_cameras;
  std::map<std::shared_ptr<const Graph::Material>, std::unique_ptr<Pipeline>, std::owner_less<void>> m_pipelines;
};
} // namespace

ForwardRenderFeature::ForwardRenderFeature(std::shared_ptr<SceneProvider> provider,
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

RenderFeatureResult ForwardRenderFeature::BuildGraph(RenderFeatureBuildContext& context)
{
  RenderFeatureResult result;
  auto& colors = result.outputs[ColorOutput];
  auto pages = GetSceneProvider().BuildGraph({context.graph});
  std::erase_if(pages, [](const MeshPage& page) { return page.draws.empty(); });
  auto draw = std::make_shared<ForwardDraw>(context.device);
  const auto lights = GetSceneProvider().BuildLightGraph({context.graph});
  draw->Initialize(*m_materials, pages, lights.count, context.family.views.size());
  for (std::size_t i = 0; i < context.family.views.size(); ++i)
  {
    const auto& view = context.family.views[i];
    const auto size = view.resolution;
    struct Pass
    {
      RenderGraphResource color, depth;
      std::vector<MeshPage> pages;
      LightPage lights;
    };
    const auto& pass = context.graph.AddPass<Pass>("Forward",
        [size, &pages, &lights](RenderGraph::Builder& builder, Pass& data)
        {
          data.pages = pages;
          data.lights = lights;
          if (lights.count)
            data.lights.buffer = builder.Read(lights.buffer);
          for (auto& page : data.pages)
          {
            page.vertices = builder.Read(page.vertices);
            page.indices = builder.Read(page.indices);
            page.instances = builder.Read(page.instances);
            page.transforms = builder.Read(page.transforms);
          }
          data.color = builder.Write(builder.Create<RenderGraphImage>("Forward color",
              {size.x, size.y, colorFormat,
               ImageUsage::Sampled | ImageUsage::ColorAttachment | ImageUsage::TransferSource}));
          data.depth = builder.Write(builder.Create<RenderGraphImage>("Forward depth",
              {size.x, size.y, depthFormat, ImageUsage::DepthAttachment}));
        },
        [draw, frame = context.frame, size, i](const Pass& data, FrameGraphPassResources& resources,
                                               RenderGraphExecutePassContext& execute)
        {
          auto& commands = *execute.commandList;
          commands.BeginRendering({
              .colorAttachment = resources.get<RenderGraphImage>(data.color).viewHandle,
              .depthAttachment = resources.get<RenderGraphImage>(data.depth).viewHandle,
              .clearColor = true, .clearColorValue = {0, 0, 0}, .clearDepth = true,
              .width = size.x, .height = size.y});
          if (frame->active)
            draw->Draw(commands, resources, data.pages, data.lights.buffer, i, frame->views[i]);
          commands.EndRendering();
        });
    colors.push_back({.view = view.id, .image = pass.color, .viewport = {0, 0, size.x, size.y},
                      .format = colorFormat, .encoding = RenderColorEncoding::SRGB});
  }
  return result;
}
} // namespace Lighthouse
