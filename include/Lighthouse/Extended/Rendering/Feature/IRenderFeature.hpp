#pragma once

#include "Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp"
#include "Lighthouse/Extended/Rendering/RenderViewFamily.hpp"
#include <cstdint>
#include <unordered_map>
namespace Lighthouse
{
struct RenderUpdateContext
{
  //ResourceRequests& resources; // Existing stub API; unchanged by this infrastructure.
  float deltaTime{};
  std::uint64_t frameId{};
};
struct RenderFeatureBuildContext
{
  RenderGraph& graph;
};
struct RenderFeatureResult
{
  std::unordered_map<std::uint32_t, std::vector<RenderOutputTarget>> outputs;
};
class IRenderFeature
{
public:
  virtual ~IRenderFeature() = default;
  virtual void Update(RenderUpdateContext&) {}
  virtual std::uint64_t GetConfigurationRevision() const noexcept
  {
    return 0;
  }
  virtual RenderFeatureResult BuildGraph(RenderFeatureBuildContext&) = 0;
};
} // namespace Lighthouse