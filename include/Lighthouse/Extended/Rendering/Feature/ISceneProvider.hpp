#pragma once

#include "Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp"
namespace Lighthouse
{
struct SceneProviderContext
{
  RenderGraph& graph;
};
class ISceneProvider
{
public:
  virtual ~ISceneProvider() = default;

  virtual void BuildGraph(const SceneProviderBuildContext& context) = 0;
};
} // namespace Lighthouse