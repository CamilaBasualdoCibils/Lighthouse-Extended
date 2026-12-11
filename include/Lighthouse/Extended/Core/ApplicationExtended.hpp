#pragma once

#include <Lighthouse/Extended/Core/IApplicationSystem.hpp>
#include <Lighthouse/Engine/Core/Application.hpp>
#include <Lighthouse/Engine/Rendering/RenderTechnique.hpp>
#include <typeindex>

namespace Lighthouse
{
class Renderer;

class IApplicationExtended : public IApplication
{
public:
  ~IApplicationExtended() override;
  void OnStart() final;
  void OnUpdate(float deltaTime) final;
  Renderer& GetRenderer();


  template <std::derived_from<IApplicationSystem> T, class... Args>
  T& RegisterSystem(Args&&... args)
  {
    if (auto* system = GetSystem<T>())
      return *system;
    auto system = std::make_unique<T>(std::forward<Args>(args)...);
    auto& result = *system;
    AddSystem(typeid(T), std::move(system));
    return result;
  }

  template <std::derived_from<IApplicationSystem> T>
  T* GetSystem() const noexcept
  {
    return static_cast<T*>(FindSystem(typeid(T)));
  }

  template <std::derived_from<IApplicationSystem> T>
  bool UnregisterSystem()
  {
    return RemoveSystem(typeid(T));
  }

protected:
  IApplicationExtended& GetApplication() noexcept { return *this; }

  virtual void OnStartExtended() = 0;
  virtual void OnUpdateExtended(float deltaTime) = 0;
  virtual void OnPreRender() {}
  // Runs after the CPU render call returns. GPU work may still be in flight.
  virtual void OnPostRender() {}

private:
  using IApplication::GetComposer;
  void CallRender();
  struct RegisteredSystem
  {
    std::type_index type;
    std::unique_ptr<IApplicationSystem> system;
  };
  IApplicationSystem* FindSystem(std::type_index) const noexcept;
  void AddSystem(std::type_index, std::unique_ptr<IApplicationSystem>);
  bool RemoveSystem(std::type_index);

  TechniqueRef<Renderer> m_renderer;
  std::vector<RegisteredSystem> m_systems;
  bool m_dispatching{};
};
} // namespace Lighthouse
