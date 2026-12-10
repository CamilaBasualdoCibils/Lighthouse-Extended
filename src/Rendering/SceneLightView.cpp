#include <Lighthouse/Extended/Rendering/Feature/Scene/ILightView.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/World/Scene.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#include <cmath>
#include <set>

namespace Lighthouse
{
struct SceneLightView::Storage
{
  explicit Storage(IRenderDevice& device) : device(device) {}
  ~Storage()
  {
    if (buffer) device.DestroyBuffer(buffer);
  }

  IRenderDevice& device;
  BufferHandle buffer{};
  ImportedRenderGraphBuffer::Desc desc{};
  std::uint32_t count{};
};

static_assert(sizeof(LightPage::Light) == 64);

void SceneLightView::SetScene(IRenderDevice& device, const Scene& scene)
{
  std::vector<LightPage::Light> lights;
  const auto& registry = scene.Registry();
  for (const auto entity : registry.view<Light>())
  {
    const auto& light = registry.get<Light>(entity);
    if (!light.enabled || light.intensity <= 0 ||
        (light.type != LightType::Directional && light.range <= 0))
      continue;

    Mat4 world(1.0f);
    std::set<entt::entity> visited;
    for (auto current = entity; registry.valid(current);)
    {
      const auto* transform = registry.try_get<Transform>(current);
      if (!transform)
        break;
      if (!visited.insert(current).second)
        throw std::logic_error("Cycle in light transform hierarchy");
      world = transform->GetMatrix() * world;
      current = transform->GetParent().value_or(entt::null);
    }
    if (lights.size() == LightPage::MaxLights)
      throw std::invalid_argument("SceneLightView supports at most " + std::to_string(LightPage::MaxLights) +
                                  " enabled lights");
    auto direction = -Vec3(world[2]);
    const auto length = glm::length(direction);
    direction = length > 0 ? direction / length : Vec3(0, 0, -1);
    lights.push_back({Vec4(Vec3(world[3]), light.range), Vec4(direction, float(light.type)),
        Vec4(light.color * light.intensity, 0),
        {std::cos(glm::radians(light.innerAngle)), std::cos(glm::radians(light.outerAngle)), 0, 0}});
  }

  if (lights.empty())
  {
    m_storage.reset();
    return;
  }
  auto storage = std::make_shared<Storage>(device);
  const auto bytes = std::as_bytes(std::span(lights));
  storage->desc = {bytes.size(), BufferUsage::Uniform};
  storage->buffer = device.CreateBuffer({
      .size = bytes.size(), .usage = BufferUsage::Uniform, .initialData = bytes});
  storage->count = static_cast<std::uint32_t>(lights.size());
  m_storage = std::move(storage);
}

LightPage SceneLightView::BuildGraph(RenderGraph& graph)
{
  if (!m_storage)
    return {};
  return {
      .buffer = graph.Import("Scene lights", m_storage->desc, ImportedRenderGraphBuffer{m_storage->buffer}),
      .count = m_storage->count,
      .storage = m_storage};
}
} // namespace Lighthouse
