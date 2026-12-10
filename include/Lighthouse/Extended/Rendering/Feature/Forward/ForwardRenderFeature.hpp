#pragma once

#include <Lighthouse/Extended/Rendering/Feature/IRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>

namespace Lighthouse
{
class ForwardRenderFeature final : public IRenderFeature
{
public:
  static constexpr std::uint32_t ColorOutput = 0;
  explicit ForwardRenderFeature(std::shared_ptr<SceneProvider> provider,
      std::shared_ptr<const Extended::Materials::MaterialSystem> materials = {});
  RenderFeatureResult BuildGraph(RenderFeatureBuildContext& context) override;

private:
  std::shared_ptr<const Extended::Materials::MaterialSystem> m_materials;
};
} // namespace Lighthouse
