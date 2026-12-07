#pragma once

#include "Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp"
#include "Lighthouse/Engine/Rendering/RenderTechnique.hpp"
#include "Lighthouse/Extended/Rendering/Feature/IRenderFeature.hpp"
#include "Lighthouse/Extended/Rendering/RenderViewFamily.hpp"
#include "RenderViewFamily.hpp"
namespace Lighthouse
{


struct RenderFeatureViewBuildContext
{
  RenderGraph& graph;
};
class RenderFeatureView
{
public:
  using ViewSource = std::move_only_function<RenderViewFamily()>;
  explicit RenderFeatureView();
  template <class T, class... Args>
    requires std::derived_from<T, IRenderFeature>
  T& SetRenderFeature(Args&&... args)
  {
    auto feature = std::make_shared<T>(std::forward<Args>(args)...);
    auto& result = *feature;
    m_feature = std::move(feature);
    Invalidate();
    return result;
  }
  void SetViewFamily(RenderViewFamily family) { m_viewVariant = std::move(family); }
  void SetViewFamily(ViewSource source) { m_viewVariant = std::move(source); }
  void Invalidate() noexcept
  {
    ++m_revision;
    m_result = {};
  }
  bool NeedsRebuild() const noexcept;

  virtual RenderFeatureResult
  BuildGraph(RenderFeatureViewBuildContext& context) = 0;

private:
  friend class Renderer;
  std::shared_ptr<IRenderFeature> m_feature;
  std::uint64_t m_revision{1}, m_compiledRevision{},
      m_compiledFeatureRevision{};
  RenderFeatureResult m_result;
  std::variant<std::monostate, RenderViewFamily, ViewSource> m_viewVariant;
};

class Renderer final : public IRenderTechnique
{
public:
  Renderer() = default;
  ~Renderer() override = default;

  void BuildGraph(TechniqueBuildContext& context) override {}
  RenderFeatureView& CreateView();
  bool RemoveView(RenderFeatureView& view);
};
} // namespace Lighthouse