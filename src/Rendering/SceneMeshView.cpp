#include <Lighthouse/Extended/Rendering/Feature/Scene/IMeshView.hpp>
#include <Lighthouse/Extended/Rendering/Resources/ResourceResolver.hpp>
#include <Lighthouse/Extended/World/Scene.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#include <atomic>
#include <set>

namespace Lighthouse
{
struct MeshPageStorage
{
  explicit MeshPageStorage(IRenderDevice& renderDevice) : device(renderDevice) {}
  ~MeshPageStorage()
  {
    for (const auto& buffer : buffers)
      if (buffer.handle)
        device.DestroyBuffer(buffer.handle);
  }

  struct Allocation
  {
    BufferHandle handle;
    ImportedRenderGraphBuffer::Desc desc;
  };

  enum Slot { Instances, Transforms, Count };

  void Upload(Slot slot, std::span<const std::byte> data, BufferUsage usage)
  {
    buffers[slot] = {device.CreateBuffer({.size = data.size(), .usage = usage,
                                          .initialData = data}),
                     {data.size(), usage}};
  }

  RenderGraphResource Import(RenderGraph& graph, Slot slot, const char* name) const
  {
    const auto& buffer = buffers[slot];
    return graph.Import(name, buffer.desc, ImportedRenderGraphBuffer{buffer.handle});
  }

  IRenderDevice& device;
  std::array<Allocation, Count> buffers{};
  std::vector<MeshPage::Draw> draws;
};

void SceneMeshView::SetScene(IRenderDevice& device, const Scene& scene)
{
  auto resolver = ResourceResolver::Acquire(device);
  std::vector<UVec4> instances;
  std::vector<Mat4> transforms;
  auto storage = std::make_shared<MeshPageStorage>(device);
  const auto& registry = scene.Registry();
  for (auto entity : registry.view<MeshRender>())
  {
    const auto& component = registry.get<MeshRender>(entity);
    if (!component.visible || !component.mesh)
      continue;

    Mat4 world(1);
    std::set<entt::entity> visited;
    for (auto current = entity; registry.valid(current);)
    {
      const auto* transform = registry.try_get<Transform>(current);
      if (!transform)
        break;
      if (!visited.insert(current).second)
        throw std::logic_error("Cycle in scene transform hierarchy");
      world = transform->GetMatrix() * world;
      current = transform->GetParent().value_or(entt::null);
    }

    if (storage->draws.size() == UINT32_MAX)
      throw std::runtime_error("Scene mesh view exceeds 32-bit draw limits");
    const auto record = static_cast<std::uint32_t>(storage->draws.size());
    auto& draw = storage->draws.emplace_back();
    draw.material = component.material;
    draw.geometry = resolver->Resolve(component.mesh);
    if (m_wireframe)
      draw.wireGeometry = resolver->Resolve(component.mesh, true);
    instances.emplace_back(record, record, 0, 0);
    transforms.push_back(world);
  }
  if (!storage->draws.empty())
  {
    storage->Upload(MeshPageStorage::Instances, AsBytes(instances), BufferUsage::Storage);
    storage->Upload(MeshPageStorage::Transforms, AsBytes(transforms), BufferUsage::Storage);
  }

  const auto revision = m_page.geometryRevision + 1;
  const auto count = static_cast<std::uint32_t>(storage->draws.size());
  static std::atomic<MeshPageID> nextID{1};
  const auto id = m_page.id ? m_page.id : nextID.fetch_add(1, std::memory_order_relaxed);
  m_resolver = std::move(resolver);
  m_page = {.id = id, .meshCount = count, .instanceCount = count,
            .geometryRevision = revision, .instanceRevision = revision,
            .draws = storage->draws,
            .storage = std::move(storage)};
}

std::span<const MeshPage> SceneMeshView::BuildGraph(RenderGraph& graph)
{
  if (!m_page.meshCount)
    return {};
  const auto& storage = *m_page.storage;
  m_page.geometryUploads = m_resolver->BuildUploadGraph(graph);
  m_page.instances = storage.Import(graph, MeshPageStorage::Instances, "Scene instances");
  m_page.transforms = storage.Import(graph, MeshPageStorage::Transforms, "Scene transforms");
  return std::span(&m_page, 1);
}
} // namespace Lighthouse
