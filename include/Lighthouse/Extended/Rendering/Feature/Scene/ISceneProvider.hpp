#pragma once

#include <Lighthouse/Engine/Rendering/RenderTechnique.hpp>
#include <Lighthouse/Extended/World/Scene.hpp>

namespace Lighthouse
{
class ISceneProvider
{
public:
  virtual ~ISceneProvider() = default;
  virtual const Scene& GetScene() const noexcept = 0;
  virtual void BuildGraph(TechniqueBuildContext&) = 0;
  virtual void PrepareFrame() = 0;
};
}
