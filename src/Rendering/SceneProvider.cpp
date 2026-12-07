#include <Lighthouse/Extended/Rendering/Feature/Scene/SceneProvider.hpp>

namespace Lighthouse
{
void SceneProvider::SetScene(Scene scene)
{
  ++m_revision;
  for (const auto& view : m_providers)
    view->SetScene(m_device, scene);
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
