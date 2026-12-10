#pragma once

namespace Lighthouse
{
class IRenderDevice;
class Scene;

class ISceneView
{
public:
  virtual ~ISceneView() = default;
  virtual void SetScene(IRenderDevice& device, const Scene& scene) = 0;
};
} // namespace Lighthouse
