#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>

#include <stdexcept>

namespace Lighthouse
{
void IApplicationExtended::OnStart()
{
  m_renderer = GetComposer().AddTechnique<Renderer>();
  OnStartExtended();
}

Renderer& IApplicationExtended::GetRenderer()
{
  auto* renderer = GetComposer().GetTechnique(m_renderer);
  if (!renderer)
    throw std::logic_error("Extended renderer is unavailable");
  return *renderer;
}
} // namespace Lighthouse
