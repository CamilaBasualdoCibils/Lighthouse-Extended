#pragma once

#include <Lighthouse/Extended/Core/IApplicationSystem.hpp>
#include <Lighthouse/Extended/World/Scene.hpp>
#include <Lighthouse/Engine/Rendering/RenderView.hpp>
#include <set>

namespace Lighthouse
{
class RenderGraphComposer;

class XRSystem final : public IApplicationSystem
{
public:
  void Initialize(IApplicationExtended&) override;
  void AddScene(Scene scene);
  bool RemoveScene(const Scene& scene);
  void Update(float) override;
  void Shutdown() noexcept override;
private:
  friend class IApplicationExtended;
  void BeginFrame();
  void FinishFrame() noexcept;

  struct TrackedScene
  {
    Scene scene;
    std::set<EntityID> invalidEntities;
  };
  RenderGraphComposer* m_composer{};
  std::vector<TrackedScene> m_scenes;
  std::vector<RenderViewHandle> m_openViews;
};
}
