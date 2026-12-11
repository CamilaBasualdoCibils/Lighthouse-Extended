#pragma once

#include "Feature/IRenderFeature.hpp"
#include <functional>
#include <Lighthouse/Engine/Rendering/RenderTechnique.hpp>


namespace Lighthouse
{
class GraphOutputView
{
public:
  template <class T, class... Args>
    requires std::derived_from<T, IRenderFeature>
  T& SetRenderFeature(Args&&... args)
  {
    auto feature = std::make_unique<T>(std::forward<Args>(args)...);
    auto& result = *feature;
    m_feature = std::move(feature);
    Invalidate();
    return result;
  }

  void Invalidate() noexcept;
  std::shared_ptr<const PreparedCameraViews> CameraViews() const noexcept { return m_frame; }
  bool NeedsRebuild() const noexcept;
  const RenderFeatureResult& GetResult() const noexcept { return m_result; }

private:
  friend class Renderer;
  void BuildGraph(TechniqueBuildContext&, const std::shared_ptr<ISceneProvider>&);

  std::unique_ptr<IRenderFeature> m_feature;
  std::shared_ptr<PreparedCameraViews> m_frame;
  RenderFeatureResult m_result;
  bool m_dirty{true};
};

using RenderFeatureView = GraphOutputView;

class Renderer final : public IRenderTechnique
{
public:
  void BuildGraph(TechniqueBuildContext& context) override;
  void PrepareFrame() override;
  GraphOutputView& CreateGraphOutputView();
  RenderFeatureView& CreateView() { return CreateGraphOutputView(); }
  bool RemoveView(RenderFeatureView& view);
  void SetFrameUpdate(std::function<void()> update) { m_frameUpdate = std::move(update); }
  void SetSceneProvider(std::shared_ptr<ISceneProvider> provider);
  // Create a route that presents the feature color output directly.
  GraphOutputView& BindCamera(Entity camera, RenderViewHandle output);
  // Bind an existing route for custom composition, or render to an offscreen extent.
  void BindCamera(Entity camera, RenderViewHandle output, GraphOutputView& route);
  void BindCamera(Entity camera, UVec2 extent, GraphOutputView& route);
  bool NeedsRebuild() const noexcept;
  bool UnbindCamera(const Entity& camera, RenderViewHandle output);

private:
  struct Binding
  {
    Entity camera;
    RenderViewHandle output;
    GraphOutputView* route;
    RenderViewID id;
    UVec2 extent{};
    bool present{};
  };
  void SetBinding(Entity, RenderViewHandle, GraphOutputView&, UVec2 extent = {});
  void RefreshCameras(bool building);
  std::shared_ptr<ISceneProvider> m_provider;
  std::function<void()> m_frameUpdate;
  RenderGraphComposer* m_composer{};
  std::vector<Binding> m_bindings;
  std::vector<std::unique_ptr<RenderFeatureView>> m_views;
};
} // namespace Lighthouse
