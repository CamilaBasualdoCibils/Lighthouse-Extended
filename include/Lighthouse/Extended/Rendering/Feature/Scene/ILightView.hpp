#pragma once

#include "ISceneView.hpp"
#include <Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp>
#include <Lighthouse/Extended/Math/Types.hpp>

namespace Lighthouse
{
struct LightPage
{
  // One light occupies four float4 registers in the uniform buffer.
  struct Light
  {
    Vec4 positionAndRange;
    Vec4 directionAndType;
    Vec4 radiance;
    Vec4 cone;
  };
  static constexpr std::uint32_t MaxLights = 2048;

  RenderGraphResource buffer{kInvalidGraphResource};
  std::uint32_t count{};
  std::shared_ptr<const void> storage;
};

class ILightView : public ISceneView
{
public:
  virtual LightPage BuildGraph(RenderGraph& graph) = 0;
};

class SceneLightView final : public ILightView
{
public:
  void SetScene(IRenderDevice& device, const Scene& scene) override;
  LightPage BuildGraph(RenderGraph& graph) override;

private:
  struct Storage;
  std::shared_ptr<const Storage> m_storage;
};
} // namespace Lighthouse
