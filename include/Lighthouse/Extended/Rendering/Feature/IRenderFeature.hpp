#pragma once

#include "Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp"
#include "Lighthouse/Extended/Rendering/PreparedCameraViews.hpp"
#include "Scene/ISceneProvider.hpp"
#include <cstdint>
#include <unordered_map>
namespace Lighthouse
{
struct RenderFeatureBuildContext
{
  RenderGraph& graph;
  IRenderDevice& device;
  std::shared_ptr<ISceneProvider> provider;
  std::shared_ptr<const PreparedCameraViews> frame;
};
struct RenderFeatureResult
{
  static constexpr std::uint32_t ColorOutput = 0;
  std::unordered_map<std::uint32_t, std::vector<RenderOutputTarget>> outputs;
};
class IRenderFeature
{
public:
  virtual ~IRenderFeature() = default;
  virtual RenderFeatureResult BuildGraph(RenderFeatureBuildContext&) = 0;
};
} // namespace Lighthouse
