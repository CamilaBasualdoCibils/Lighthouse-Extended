#pragma once

#include <entt/entity/registry.hpp>
#include <unordered_map>

namespace Lighthouse
{
using SceneImportEntityMapping = std::unordered_map<entt::entity, entt::entity>;

namespace Detail
{
struct SceneImportComponentHooks
{
  entt::registry::common_type& (*createStorage)(entt::registry&, entt::id_type);
  void (*remap)(void*, const SceneImportEntityMapping&);
};

bool RegisterSceneImportComponent(entt::id_type type, SceneImportComponentHooks hooks);

template<class Component>
constexpr auto SceneImportRemapper()
{
  using Remap = decltype(SceneImportComponentHooks::remap);
  if constexpr (requires(Component& value, const SceneImportEntityMapping& mapping)
                { RemapSceneImportReferences(value, mapping); })
  {
    return Remap{[](void* value, const SceneImportEntityMapping& mapping)
    {
      RemapSceneImportReferences(*static_cast<Component*>(value), mapping);
    }};
  }
  else
    return Remap{};
}
}

// Entity::Add registers components automatically. Register components added
// directly to an EnTT registry before importing them into a fresh registry.
// Define RemapSceneImportReferences(Component&, const SceneImportEntityMapping&)
// beside a component type that stores entity IDs.
template<class Component>
void RegisterSceneImportComponent()
{
  static const bool registered = Detail::RegisterSceneImportComponent(entt::type_id<Component>().index(), {
      [](entt::registry& registry, entt::id_type id) -> entt::registry::common_type&
      {
        return registry.storage<Component>(id);
      },
      Detail::SceneImportRemapper<Component>()});
  (void)registered;
}
}
#ifdef LIGHTHOUSE_IMGUI
#include <algorithm>
#include <boost/describe/enum_to_string.hpp>
#include <entt/entt.hpp>
#include <imgui.h>
#include <vector>
namespace Lighthouse
{
struct ComponentInspectorInfo
{
  const char* name;
};
inline constexpr auto InspectComponentID =
    entt::hashed_string::value("InspectComponent");
inline constexpr auto InspectEntityID =
    entt::hashed_string::value("InspectEntity");
template <class Type>
bool InspectEntityComponent(entt::registry& registry, entt::entity entity)
{
  if (auto* component = registry.try_get<Type>(entity))
    return Type::InspectComponent(*component);
  return false;
}
template <class Type> bool RegisterComponentInspector(const char* name)
{
  entt::meta_factory<Type>{}
      .type(entt::type_hash<Type>::value())
      .template func<&Type::InspectComponent>(InspectComponentID)
      .template func<&InspectEntityComponent<Type>>(InspectEntityID);
  entt::meta_factory<Type>{}.template custom<ComponentInspectorInfo>(name);
  return true;
}
} // namespace Lighthouse
// Usage inside a component: LIGHTHOUSE_COMPONENT_INSPECTOR(Type, { /* draw component
// */ return false; }) The inline body and EnTT registration disappear when
// ImGui is disabled. Return true only when an edit requires rebuilding the
// render graph.
#define LIGHTHOUSE_COMPONENT_INSPECTOR(Type, ...)                                    \
private:                                                                       \
  inline static const bool s_inspectorRegistered =                             \
      ::Lighthouse::RegisterComponentInspector<Type>(#Type);                         \
                                                                               \
public:                                                                        \
  static bool InspectComponent(Type& component) __VA_ARGS__
#else
#define LIGHTHOUSE_COMPONENT_INSPECTOR(Type, ...)
#endif
