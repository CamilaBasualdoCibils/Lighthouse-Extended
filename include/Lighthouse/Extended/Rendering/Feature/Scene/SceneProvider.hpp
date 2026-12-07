#pragma once

#include "IMeshView.hpp"
#include <Lighthouse/Extended/World/Scene.hpp>

namespace Lighthouse
{
struct SceneProviderContext
{
  RenderGraph& graph;
};

class SceneProvider
{
public:
  explicit SceneProvider(IRenderDevice& device) : m_device(device) {}

  template <typename T, typename... Args>
    requires std::derived_from<T, IMeshView>
  T& AddProvider(Args&&... args)
  {
    auto provider = std::make_unique<T>(std::forward<Args>(args)...);
    auto& result = *provider;
    if (m_scene)
      provider->SetScene(m_device, *m_scene);
    m_providers.push_back(std::move(provider));
    ++m_revision;
    return result;
  }

  void SetScene(Scene scene);
  std::vector<MeshPage> BuildGraph(const SceneProviderContext& context);
  std::uint64_t GetRevision() const noexcept { return m_revision; }

private:
  IRenderDevice& m_device;
  std::optional<Scene> m_scene;
  std::vector<std::unique_ptr<IMeshView>> m_providers;
  std::uint64_t m_revision{};
};
} // namespace Lighthouse
