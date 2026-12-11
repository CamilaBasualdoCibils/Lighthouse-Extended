#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>

#include <Lighthouse/Extended/World/Systems/XRSystem.hpp>
#include <stdexcept>

namespace Lighthouse
{
void IApplicationExtended::OnStart()
{
  m_renderer = GetComposer().AddTechnique<Renderer>(GetComposer());
  RegisterSystem<XRSystem>();
  OnStartExtended();
}

IApplicationExtended::~IApplicationExtended()
{
  m_dispatching = true;
  for (auto it = m_systems.rbegin(); it != m_systems.rend(); ++it)
    it->system->Shutdown();
}

IApplicationSystem* IApplicationExtended::FindSystem(std::type_index type) const noexcept
{
  const auto found = std::ranges::find(m_systems, type, &RegisteredSystem::type);
  return found == m_systems.end() ? nullptr : found->system.get();
}

void IApplicationExtended::AddSystem(std::type_index type, std::unique_ptr<IApplicationSystem> system)
{
  if (m_dispatching)
    throw std::logic_error("Cannot register a system during a system lifecycle callback");
  m_systems.push_back({type, std::move(system)});
  m_dispatching = true;
  try
  {
    m_systems.back().system->Initialize(*this);
  }
  catch (...)
  {
    m_systems.back().system->Shutdown();
    m_systems.pop_back();
    m_dispatching = false;
    throw;
  }
  m_dispatching = false;
}

bool IApplicationExtended::RemoveSystem(std::type_index type)
{
  if (m_dispatching)
    throw std::logic_error("Cannot unregister a system during a system lifecycle callback");
  const auto found = std::ranges::find(m_systems, type, &RegisteredSystem::type);
  if (found == m_systems.end())
    return false;
  m_dispatching = true;
  found->system->Shutdown();
  m_systems.erase(found);
  m_dispatching = false;
  return true;
}

void IApplicationExtended::OnUpdate(float deltaTime)
{
  try
  {
    if (auto* xr = GetSystem<XRSystem>())
      xr->BeginFrame();
    m_dispatching = true;
    for (const auto& entry : m_systems)
      entry.system->Update(deltaTime);
    m_dispatching = false;
    OnUpdateExtended(deltaTime);
    OnPreRender();
    CallRender();
    OnPostRender();
  }
  catch (...)
  {
    m_dispatching = false;
    if (auto* xr = GetSystem<XRSystem>())
      xr->FinishFrame();
    throw;
  }
  if (auto* xr = GetSystem<XRSystem>())
    xr->FinishFrame();
}

void IApplicationExtended::CallRender()
{
  GetRenderer().Render();
}

Renderer& IApplicationExtended::GetRenderer()
{
  auto* renderer = GetComposer().GetTechnique(m_renderer);
  if (!renderer)
    throw std::logic_error("Extended renderer is unavailable");
  return *renderer;
}
} // namespace Lighthouse
