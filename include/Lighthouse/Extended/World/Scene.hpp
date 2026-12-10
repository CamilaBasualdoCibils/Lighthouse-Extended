#pragma once
#include <Lighthouse/Extended/Resources/SceneLoadOptions.hpp>
#include <Lighthouse/Extended/World/Entity/Entity.hpp>
#include <memory>
#include <string>
namespace Lighthouse {
class Scene {
public:
 explicit Scene(std::string name);
 static Scene LoadScene(std::filesystem::path path, const SceneLoadOptions& options = {});
 Entity CreateEntity(std::string name);
 const std::string& Name() const;
 entt::registry& Registry() { return *entity_registry; }
 const entt::registry& Registry() const { return *entity_registry; }
private:
 std::shared_ptr<entt::registry> entity_registry;
 std::string m_name;
};
}
