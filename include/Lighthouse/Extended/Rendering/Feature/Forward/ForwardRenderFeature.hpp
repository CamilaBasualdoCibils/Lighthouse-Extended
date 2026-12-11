#pragma once

#include <Lighthouse/Extended/Rendering/Feature/IRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>

namespace Lighthouse
{
class ForwardRenderFeature final : public IRenderFeature
{
public:
  static constexpr std::uint32_t ColorOutput = 0;
  RenderFeatureResult BuildGraph(RenderFeatureBuildContext& context) override;

};
} // namespace Lighthouse
