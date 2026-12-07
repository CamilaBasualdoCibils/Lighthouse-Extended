#pragma once

#include <Lighthouse/Extended/Rendering/Feature/IRenderFeature.hpp>

namespace Lighthouse
{
class WireframeRenderFeature final : public IRenderFeature
{
public:
  static constexpr std::uint32_t ColorOutput = 0;
  using IRenderFeature::IRenderFeature;
  RenderFeatureResult BuildGraph(RenderFeatureBuildContext& context) override;
};
} // namespace Lighthouse
