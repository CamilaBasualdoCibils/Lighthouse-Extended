#pragma once

#include "Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp"
namespace Lighthouse
{
struct SceneProviderContext
{
  RenderGraph& graph;
};

class IMeshView
{

};
class ILightView
{

};
class SceneProvider
{
public:
  template <typename T, typename... Args> T& AddProvider(Args&&... args);

  void BuildGraph(RenderGraph& graph, const SceneProviderContext& context)
  {
    for (auto& provider : m_providers)
      provider->BuildGraph(graph, context);
  }

private:
  std::vector<std::unique_ptr<ISceneProvider>> m_providers;
};
} // namespace Lighthouse