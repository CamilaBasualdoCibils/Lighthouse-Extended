#include <Lighthouse/Extended/Rendering/Feature/Wireframe/WireframeRenderFeature.hpp>

#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace Lighthouse
{
namespace
{
constexpr auto colorFormat = ImageFormat::RGBA8Srgb;
constexpr auto depthFormat = ImageFormat::Depth32;

class WireframeDraw
{
public:
  explicit WireframeDraw(IRenderDevice& device) : m_device(device) {}
  ~WireframeDraw()
  {
    for (const auto& camera : m_cameras)
    {
      for (const auto set : camera.sets)
        m_device.DestroyDescriptorSet(set);
      if (camera.buffer) m_device.DestroyBuffer(camera.buffer);
    }
    if (m_pipeline) m_device.DestroyPipeline(m_pipeline);
    if (m_layout) m_device.DestroyPipelineLayout(m_layout);
    if (m_setLayout) m_device.DestroyDescriptorSetLayout(m_setLayout);
    if (m_fragment) m_device.DestroyModule(m_fragment);
    if (m_vertex) m_device.DestroyModule(m_vertex);
  }

  void Initialize(std::size_t pageCount, std::size_t viewCount)
  {
    if (!pageCount || !viewCount)
      return;
    const Extended::SlangSource source{
        "wireframe_scene", ExtendedEmbedded::ReadText("wireframe/Scene.slang")};
    m_vertex = m_device.CreateShaderModule(Extended::CompileSlang(source, ShaderStage::Vertex, "WireframeVS"));
    m_fragment = m_device.CreateShaderModule(Extended::CompileSlang(source, ShaderStage::Fragment, "WireframePS"));
    m_setLayout = m_device.CreateDescriptorSetLayout({.bindings = {
        {.binding = 0, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 1, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex},
        {.binding = 2, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Vertex}}});
    m_layout = m_device.CreatePipelineLayout({.sets = {m_setLayout}, .drawIndex = true});
    m_pipeline = m_device.CreatePipeline({
        .vertexShader = m_vertex, .fragmentShader = m_fragment,
        .vertexLayout = {
            .bindings = {{.stride = sizeof(MeshPage::Vertex)}},
            .attributes = {{.location = 0, .format = VertexFormat::Float3,
                            .offset = offsetof(MeshPage::Vertex, position)}}},
        .topology = PrimitiveTopology::LineList, .colorFormats = {colorFormat},
        .depthFormat = depthFormat, .layout = m_layout,
        .depthStencil = {.depthTest = true, .depthWrite = true}});
    if (!m_pipeline)
      throw std::runtime_error("Wireframe pipeline creation failed");

    m_cameras.resize(viewCount);
    for (auto& camera : m_cameras)
    {
      camera.buffer = m_device.CreateBuffer({
          .size = sizeof(Mat4), .usage = BufferUsage::Uniform,
          .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
      camera.sets.reserve(pageCount);
      for (std::size_t i = 0; i < pageCount; ++i)
        camera.sets.push_back(m_device.CreateDescriptorSet({m_setLayout}));
    }
  }

  void Draw(IRenderCommandList& commands, FrameGraphPassResources& resources,
            std::span<const MeshPage> pages, std::size_t view, const Mat4& matrix)
  {
    if (m_cameras.empty())
      return;
    const auto& camera = m_cameras.at(view);
    auto mapped = m_device.MapMemory(camera.buffer);
    std::memcpy(mapped.data(), &matrix, sizeof(matrix));
    m_device.FlushMappedMemoryRange(camera.buffer, 0, sizeof(matrix));
    m_device.UnmapMemory(camera.buffer);

    commands.BindPipeline(m_pipeline);
    const auto buffer = [&](RenderGraphResource id)
    {
      return resources.get<ImportedRenderGraphBuffer>(id).handle;
    };
    std::size_t setIndex = 0;
    for (const auto& page : pages)
    {
      BufferHandle boundVertices{}, boundIndices{};
      const auto set = camera.sets[setIndex++];
      const std::array writes{
          DescriptorWrite{.binding = 0, .resource = DescriptorBufferInfo{camera.buffer}},
          DescriptorWrite{.binding = 1, .resource = DescriptorBufferInfo{buffer(page.instances)}},
          DescriptorWrite{.binding = 2, .resource = DescriptorBufferInfo{buffer(page.transforms)}}};
      m_device.UpdateDescriptorSet(set, writes);
      commands.BindDescriptorSet(0, set);
      for (std::uint32_t i = 0; i < page.draws.size(); ++i)
      {
        const auto& draw = page.draws[i];
        const auto* mesh = MeshPage::Draw::TryGet(draw.wireGeometry);
        if (draw.wireGeometry.valid() && !mesh)
          continue;
        const auto vertexBuffer = mesh ? mesh->vertices : buffer(page.vertices);
        const auto indexBuffer = mesh ? mesh->wireIndices : buffer(page.wireIndices);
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
        commands.DrawIndexedRange(mesh ? mesh->wireIndexCount : draw.indexCount * 2,
                                  mesh ? 0 : draw.firstIndex * 2, 0);
      }
    }
  }

private:
  struct Camera
  {
    BufferHandle buffer{};
    std::vector<DescriptorSetHandle> sets;
  };

  IRenderDevice& m_device;
  ShaderModuleHandle m_vertex{}, m_fragment{};
  DescriptorSetLayoutHandle m_setLayout{};
  PipelineLayoutHandle m_layout{};
  GraphicsPipelineHandle m_pipeline{};
  std::vector<Camera> m_cameras;
};
}

RenderFeatureResult WireframeRenderFeature::BuildGraph(RenderFeatureBuildContext& context)
{
  RenderFeatureResult result;
  auto& colors = result.outputs[ColorOutput];
  const auto pages = GetSceneProvider().BuildGraph({context.graph});
  std::size_t pageCount = 0;
  for (const auto& page : pages)
  {
    if (page.draws.empty())
      continue;
    if (page.wireIndices == kInvalidGraphResource &&
        std::ranges::any_of(page.draws, [](const auto& draw) { return !draw.wireGeometry.valid(); }))
      throw std::logic_error("Wireframe requires a SceneMeshView with wire indices enabled");
    ++pageCount;
  }
  auto draw = std::make_shared<WireframeDraw>(context.device);
  draw->Initialize(pageCount, context.family.views.size());

  for (std::size_t i = 0; i < context.family.views.size(); ++i)
  {
    const auto& view = context.family.views[i];
    const auto size = view.resolution;
    struct Pass
    {
      RenderGraphResource color, depth;
      std::vector<MeshPage> pages;
    };
    const auto& pass = context.graph.AddPass<Pass>("Wireframe",
        [size, &pages](RenderGraph::Builder& builder, Pass& data)
        {
          for (const auto& page : pages)
          {
            if (page.draws.empty())
              continue;
            auto& wire = data.pages.emplace_back(page);
            if (wire.geometryUploads != kInvalidGraphResource)
              builder.Read(wire.geometryUploads);
            if (wire.vertices != kInvalidGraphResource)
              wire.vertices = builder.Read(wire.vertices);
            if (wire.wireIndices != kInvalidGraphResource)
              wire.wireIndices = builder.Read(wire.wireIndices);
            wire.instances = builder.Read(wire.instances);
            wire.transforms = builder.Read(wire.transforms);
          }
          data.color = builder.Write(builder.Create<RenderGraphImage>("Wireframe color",
              {size.x, size.y, colorFormat,
               ImageUsage::Sampled | ImageUsage::ColorAttachment | ImageUsage::TransferSource}));
          data.depth = builder.Write(builder.Create<RenderGraphImage>("Wireframe depth",
              {size.x, size.y, depthFormat, ImageUsage::DepthAttachment}));
        },
        [draw, frame = context.frame, size, i](const Pass& data, FrameGraphPassResources& resources,
                                               RenderGraphExecutePassContext& execute)
        {
          auto& commands = *execute.commandList;
          commands.BeginRendering({
              .colorAttachment = resources.get<RenderGraphImage>(data.color).viewHandle,
              .depthAttachment = resources.get<RenderGraphImage>(data.depth).viewHandle,
              .clearColor = true, .clearColorValue = {0.025f, 0.025f, 0.025f},
              .clearDepth = true, .width = size.x, .height = size.y});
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
} // namespace Lighthouse
