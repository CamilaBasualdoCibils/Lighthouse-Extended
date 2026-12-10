#pragma once

#include "IMeshView.hpp"
#include "ILightView.hpp"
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
    requires (std::derived_from<T, IMeshView> || std::derived_from<T, ILightView>)
  T& AddProvider(Args&&... args)
  {
    auto provider = std::make_shared<T>(std::forward<Args>(args)...);
    auto& result = *provider;
    AddProvider(std::move(provider));
    return result;
  }

  void AddProvider(std::shared_ptr<IMeshView> provider)
  {
    if (!provider)
      throw std::invalid_argument("A scene view is required");
    if (m_scene)
      provider->SetScene(m_device, *m_scene);
    m_providers.push_back(std::move(provider));
    ++m_revision;
  }

  void AddProvider(std::shared_ptr<ILightView> provider);
  LightPage BuildLightGraph(const SceneProviderContext& context);

  void SetScene(Scene scene);
  std::vector<MeshPage> BuildGraph(const SceneProviderContext& context);
  std::uint64_t GetRevision() const noexcept { return m_revision; }

private:
  IRenderDevice& m_device;
  std::optional<Scene> m_scene;
  std::vector<std::shared_ptr<IMeshView>> m_providers;
  std::shared_ptr<ILightView> m_lights;
  std::uint64_t m_revision{};
};
} // namespace Lighthouse
