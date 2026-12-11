#pragma once

#include "Feature/IRenderFeature.hpp"
#include "GraphView.hpp"
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>


namespace Lighthouse
{
class RenderFeatureView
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
  explicit RenderFeatureView(RenderViewHandle output) : m_output(output) {}
  void BuildGraph(TechniqueBuildContext&, const std::shared_ptr<ISceneProvider>&);

  Entity m_camera;
  RenderViewID m_bindingId{};
  RenderViewHandle m_output;
  RenderViewHandle m_compiledXRSource{};
  std::unique_ptr<IRenderFeature> m_feature;
  std::shared_ptr<PreparedCameraViews> m_frame;
  RenderFeatureResult m_result;
  bool m_dirty{true};
};

class Renderer final : public IRenderTechnique
{
public:
  explicit Renderer(RenderGraphComposer& composer) : m_composer(&composer) {}
  RenderViewHandle CreateWindowView(const RenderWindowDesc& desc = {}, SwapchainConfig config = {});
  RenderViewHandle CreateXRView(std::unique_ptr<IXRSession> session);
  RenderViewHandle CreateGraphView(UVec2 extent);
  RenderViewHandle CreateXRGraphView(RenderViewHandle xrSource);
  template <std::derived_from<IRenderView> T, class... Args>
  RenderViewHandle CreateOutputView(Args&&... args)
  {
    auto handle = m_composer->CreateView<T>(std::forward<Args>(args)...);
    m_graphDirty = true;
    return handle;
  }
  template <std::derived_from<IRenderView> T = IRenderView>
  T* GetView(RenderViewHandle handle) const noexcept { return m_composer->GetView<T>(handle); }
  bool DestroyView(RenderViewHandle handle);

  template <std::derived_from<IRenderTechnique> T, class... Args>
  TechniqueRef<T> AddPostTechnique(Args&&... args)
  {
    auto ref = m_composer->AddTechnique<T>(std::forward<Args>(args)...);
    m_graphDirty = true;
    return ref;
  }
  template <class T>
  T* GetPostTechnique(TechniqueRef<T> ref) const noexcept { return m_composer->GetTechnique(ref); }
  bool RemovePostTechnique(RenderTechniqueHandle);
  IRenderDevice* GetRenderDevice() const noexcept { return m_composer->GetRenderDevice(); }
  void Compile();
  void Render();
  void ClearGraph();

  void BuildGraph(TechniqueBuildContext& context) override;
  void PrepareFrame() override;
  RenderFeatureView& CreateView(RenderViewHandle output);
  bool RemoveView(RenderFeatureView& view);
  void SetSceneProvider(std::shared_ptr<ISceneProvider> provider);
  void BindCamera(Entity camera, RenderFeatureView& view);
  void UnbindCamera(RenderFeatureView& view);
  bool NeedsRebuild() const noexcept;

private:
  bool Owns(const RenderFeatureView&) const noexcept;
  void RefreshCameras(bool building);
  void RouteOutput(TechniqueBuildContext&, RenderFeatureView&);
  std::shared_ptr<ISceneProvider> m_provider;
  friend class XRSystem;
  RenderGraphComposer* m_composer;
  bool m_graphDirty{true};
  std::vector<std::unique_ptr<RenderFeatureView>> m_views;
};
} // namespace Lighthouse
