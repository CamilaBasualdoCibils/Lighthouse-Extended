#pragma once

#include "Feature/IRenderFeature.hpp"
#include <Lighthouse/Engine/Rendering/RenderTechnique.hpp>
#include <functional>
#include <variant>

namespace Lighthouse
{
class GraphOutputView
{
public:
  using ViewSource = std::move_only_function<RenderViewFamily()>;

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

  void SetViewFamily(RenderViewFamily family);
  void SetViewFamily(ViewSource source);
  void Invalidate() noexcept;
  bool NeedsRebuild() const noexcept;
  const RenderFeatureResult& GetResult() const noexcept { return m_result; }

private:
  friend class Renderer;
  void BuildGraph(TechniqueBuildContext& context);
  void PrepareFrame();

  std::unique_ptr<IRenderFeature> m_feature;
  std::variant<RenderViewFamily, ViewSource> m_source;
  std::shared_ptr<RenderViewFamily> m_frame;
  RenderFeatureResult m_result;
  std::uint64_t m_compiledFeatureRevision{};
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

private:
  std::vector<std::unique_ptr<RenderFeatureView>> m_views;
};
} // namespace Lighthouse
