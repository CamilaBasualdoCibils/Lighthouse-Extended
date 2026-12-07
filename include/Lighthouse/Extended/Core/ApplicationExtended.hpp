#pragma once

#include <Lighthouse/Engine/Core/Application.hpp>
#include <Lighthouse/Engine/Rendering/RenderTechnique.hpp>

namespace Lighthouse
{
class Renderer;

class IApplicationExtended : public IApplication
{
public:
  void OnStart() final;

protected:
  Renderer& GetRenderer();
  virtual void OnStartExtended() = 0;

private:
  TechniqueRef<Renderer> m_renderer;
};
} // namespace Lighthouse
