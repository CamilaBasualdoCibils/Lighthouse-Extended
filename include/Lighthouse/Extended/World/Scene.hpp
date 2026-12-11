#pragma once
#include <Lighthouse/Extended/Resources/SceneLoadOptions.hpp>
#include <Lighthouse/Extended/World/Entity/Entity.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>
#include <memory>
#include <string>
#include <vector>
namespace Lighthouse {
struct SceneImportOptions
{
    std::optional<EntityID> parent;
    Transform transform{};
};

struct SceneImportResult
{
    std::vector<EntityID> rootEntities;
    SceneImportEntityMapping entityMapping;
};

Mat4 SceneWorldMatrix(const entt::registry&, EntityID);

class Scene {
public:
 explicit Scene(std::string name);
 static Scene LoadScene(std::filesystem::path path, const SceneLoadOptions& options = {});
 // The import transform is local to the given parent, or to the destination root.
 // Importing from another handle to this same registry is an error.
 SceneImportResult Import(const Scene& source, const SceneImportOptions& options = {});
 bool Contains(const Entity& entity) const noexcept
 {
   return entity.m_registry.lock() == entity_registry && entity.IsValid();
 }
 Entity CreateEntity(std::string name);
 const std::string& Name() const;
 // Scene handles share one registry. Keep registry access on the application thread
 // or serialize it externally. Resource jobs use independent snapshots.
 entt::registry& Registry() { return *entity_registry; }
 const entt::registry& Registry() const { return *entity_registry; }
private:
 std::shared_ptr<entt::registry> entity_registry;
 std::string m_name;
};
}
