#pragma once

#include <Lighthouse/Extended/Rendering/Feature/IRenderFeature.hpp>

namespace Lighthouse
{
class DeferredRenderFeature final : public IRenderFeature
{
public:
  static constexpr std::uint32_t ColorOutput = 0;
  RenderFeatureResult BuildGraph(RenderFeatureBuildContext&) override;
};
}
