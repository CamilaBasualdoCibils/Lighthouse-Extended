#pragma once

#include <Lighthouse/Extended/Rendering/Feature/IRenderFeature.hpp>
#include <Lighthouse/Engine/Rendering/RenderView.hpp>

namespace Lighthouse
{
// An offscreen destination whose images are produced by a render feature.
class GraphView final : public IRenderView
{
public:
  explicit GraphView(UVec2 extent) : m_extent(extent)
  {
    if (!extent.x || !extent.y)
      throw std::invalid_argument("Graph view extent must be nonzero");
  }
  explicit GraphView(RenderViewHandle xrSource) : m_xrSource(xrSource) {}
  UVec2 Extent() const noexcept { return m_extent; }
  RenderViewHandle XRSource() const noexcept { return m_xrSource; }
  const RenderFeatureResult& GetResult() const noexcept { return m_result; }

  void BuildGraph(ViewBuildContext&) override { m_result = {}; }

private:
  friend class Renderer;
  UVec2 m_extent{};
  RenderViewHandle m_xrSource{};
  RenderFeatureResult m_result;
};
}
