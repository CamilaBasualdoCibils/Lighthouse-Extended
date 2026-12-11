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

class Scene {
public:
 explicit Scene(std::string name);
 static Scene LoadScene(std::filesystem::path path, const SceneLoadOptions& options = {});
 // The import transform is local to the given parent, or to the destination root.
 // Importing from another handle to this same registry is an error.
 SceneImportResult Import(const Scene& source, const SceneImportOptions& options = {});
 Entity CreateEntity(std::string name);
 const std::string& Name() const;
 entt::registry& Registry() { return *entity_registry; }
 const entt::registry& Registry() const { return *entity_registry; }
private:
 std::shared_ptr<entt::registry> entity_registry;
 std::string m_name;
};
}
