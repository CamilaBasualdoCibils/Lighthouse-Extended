#include <Lighthouse/Extended/Rendering/Feature/Scene/SceneProvider.hpp>

namespace Lighthouse
{
void SceneProvider::AddProvider(std::shared_ptr<ILightView> provider)
{
  if (!provider)
    throw std::invalid_argument("A light view is required");
  if (m_scene)
    provider->SetScene(m_device, *m_scene);
  m_lights = std::move(provider);
  ++m_revision;
}

LightPage SceneProvider::BuildLightGraph(const SceneProviderContext& context)
{
  return m_lights ? m_lights->BuildGraph(context.graph) : LightPage{};
}

void SceneProvider::SetScene(Scene scene)
{
  ++m_revision;
  for (const auto& view : m_providers)
    view->SetScene(m_device, scene);
  if (m_lights)
    m_lights->SetScene(m_device, scene);
  m_scene = std::move(scene);
}

std::vector<MeshPage> SceneProvider::BuildGraph(const SceneProviderContext& context)
{
  std::vector<MeshPage> pages;
  for (const auto& view : m_providers)
  {
    const auto viewPages = view->BuildGraph(context.graph);
    pages.insert(pages.end(), viewPages.begin(), viewPages.end());
  }
  return pages;
}
} // namespace Lighthouse
