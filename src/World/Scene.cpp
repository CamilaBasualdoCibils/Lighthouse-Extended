#include <Lighthouse/Extended/World/Entity/XROriginComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XRControllerComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XRCameraComponent.hpp>
#include <Lighthouse/Extended/World/Scene.hpp>
#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>

#include <algorithm>
#include <mutex>
#include <ranges>

namespace Lighthouse {
namespace
{
struct ImportComponentCatalog
{
    std::mutex mutex;
    std::unordered_map<entt::id_type, Detail::SceneImportComponentHooks> entries;
};

ImportComponentCatalog& ImportComponents()
{
    static ImportComponentCatalog catalog;
    return catalog;
}

Detail::SceneImportComponentHooks FindImportHooks(entt::id_type type)
{
    auto& catalog = ImportComponents();
    const std::scoped_lock lock(catalog.mutex);
    const auto entry = catalog.entries.find(type);
    return entry == catalog.entries.end() ? Detail::SceneImportComponentHooks{} : entry->second;
}
}

bool Detail::RegisterSceneImportComponent(entt::id_type type, SceneImportComponentHooks hooks)
{
    auto& catalog = ImportComponents();
    const std::scoped_lock lock(catalog.mutex);
    catalog.entries.try_emplace(type, hooks);
    return true;
}

Scene::Scene(std::string name) : entity_registry(std::make_shared<entt::registry>()), m_name(std::move(name)) {}
Scene Scene::LoadScene(std::filesystem::path path, const SceneLoadOptions& options)
{
    return Resource::LoadScene(std::move(path), options).GetDefaultScene();
}

SceneImportResult Scene::Import(const Scene& source, const SceneImportOptions& options)
{
    const auto& sourceRegistry = source.Registry();
    auto& targetRegistry = Registry();
    if (&sourceRegistry == &targetRegistry)
        throw std::invalid_argument("Cannot import a scene into its own registry");
    if (options.parent && !targetRegistry.valid(*options.parent))
        throw std::invalid_argument("Scene import parent is not a valid destination entity");

    RegisterSceneImportComponent<EntityName>();
    RegisterSceneImportComponent<Transform>();
    RegisterSceneImportComponent<MeshRender>();
    RegisterSceneImportComponent<CameraComponent>();
    RegisterSceneImportComponent<XROriginComponent>();
    RegisterSceneImportComponent<XRControllerComponent>();
    RegisterSceneImportComponent<XRCameraComponent>();
    RegisterSceneImportComponent<Light>();

    const auto& sourceEntities = *sourceRegistry.storage<EntityID>();
    std::vector<EntityID> entities;
    std::vector<EntityID> roots;
    entities.reserve(sourceEntities.free_list());
    std::unordered_map<EntityID, std::vector<EntityID>> children;
    for (const auto [entity] : sourceEntities.each())
    {
        entities.push_back(entity);
        const auto* transform = sourceRegistry.try_get<Transform>(entity);
        const auto parent = transform ? transform->GetParent() : std::nullopt;
        if (parent)
        {
            if (!sourceRegistry.valid(*parent))
                throw std::invalid_argument("Scene import source contains an invalid transform parent");
            children[*parent].push_back(entity);
        }
        else
            roots.push_back(entity);
    }

    // A valid hierarchy visits every entity once from the roots.
    auto traversal = roots;
    for (std::size_t i = 0; i < traversal.size(); ++i)
        if (const auto entry = children.find(traversal[i]); entry != children.end())
            traversal.insert(traversal.end(), entry->second.begin(), entry->second.end());
    if (traversal.size() != entities.size())
        throw std::invalid_argument("Scene import source contains a transform cycle");

    struct Pool
    {
        entt::id_type id;
        const entt::registry::common_type* source;
        entt::registry::common_type* destination;
        Detail::SceneImportComponentHooks hooks;
    };
    std::vector<Pool> pools;
    for (const auto [id, storage] : sourceRegistry.storage())
    {
        if (std::ranges::none_of(storage, [&](EntityID entity) { return sourceRegistry.valid(entity); }))
            continue;
        auto* destination = targetRegistry.storage(id);
        if (destination && destination->info() != storage.info())
            throw std::invalid_argument("Scene import component storage type conflict");
        const auto hooks = FindImportHooks(storage.info().index());
        if (!destination && !hooks.createStorage)
            throw std::invalid_argument("Scene import cannot create storage for unregistered component " +
                std::string(storage.info().name()));
        pools.push_back({id, &storage, destination, hooks});
    }

    SceneImportResult result;
    result.entityMapping.reserve(entities.size());
    result.rootEntities.reserve(roots.size());
    std::vector<EntityID> created;
    created.reserve(entities.size());
    auto transform = options.transform;
    const auto importMatrix = transform.GetMatrix();
    const bool needsRootPlacement = options.parent.has_value() || importMatrix != Mat4(1.0f);

    try
    {
        for (const auto entity : entities)
        {
            const auto destination = targetRegistry.create();
            created.push_back(destination);
            result.entityMapping.emplace(entity, destination);
        }

        for (auto& pool : pools)
        {
            if (!pool.destination)
                pool.destination = &pool.hooks.createStorage(targetRegistry, pool.id);
            for (const auto entity : *pool.source)
            {
                const auto mapped = result.entityMapping.find(entity);
                if (mapped == result.entityMapping.end())
                    continue;
                const auto copied = pool.destination->push(mapped->second, pool.source->value(entity));
                if (copied == pool.destination->end())
                    throw std::invalid_argument("Scene import cannot copy component " +
                        std::string(pool.source->info().name()));
            }
        }

        for (const auto& pool : pools)
        {
            const bool transformStorage = pool.source->info() == entt::type_id<Transform>();
            if (!transformStorage && !pool.hooks.remap)
                continue;
            for (const auto entity : *pool.source)
            {
                const auto mapped = result.entityMapping.find(entity);
                if (mapped == result.entityMapping.end())
                    continue;
                auto* component = pool.destination->value(mapped->second);
                if (transformStorage)
                {
                    auto& local = *static_cast<Transform*>(component);
                    if (const auto parent = local.GetParent())
                        local.SetParent(result.entityMapping.at(*parent));
                }
                else if (component)
                    pool.hooks.remap(component, result.entityMapping);
            }
        }

        for (const auto root : roots)
        {
            const auto destination = result.entityMapping.at(root);
            result.rootEntities.push_back(destination);
            if (!needsRootPlacement)
                continue;

            auto& local = targetRegistry.get_or_emplace<Transform>(destination);
            local.SetMatrix(importMatrix * local.GetMatrix());
            if (options.parent)
                local.SetParent(*options.parent);
        }
    }
    catch (...)
    {
        for (const auto entity : created | std::views::reverse)
            targetRegistry.destroy(entity);
        throw;
    }
    return result;
}

Entity Scene::CreateEntity(std::string name) {
    const auto entity = entity_registry->create();
    return Entity{entity_registry, entity, std::move(name)};
}

const std::string& Scene::Name() const {
    return m_name;
}

}

Lighthouse::Mat4 Lighthouse::SceneWorldMatrix(const entt::registry& registry, EntityID entity)
{
  const auto* local = registry.valid(entity) ? registry.try_get<Transform>(entity) : nullptr;
  if (!local || !local->HasParent())
    return local ? local->GetMatrix() : Mat4(1.0f);

  Mat4 world(1.0f);
  std::vector<EntityID> visited;
  for (auto current = entity; registry.valid(current);)
  {
    const auto* transform = registry.try_get<Transform>(current);
    if (!transform)
      break;
    if (std::ranges::find(visited, current) != visited.end())
      throw std::logic_error("Cycle in scene transform hierarchy");
    visited.push_back(current);
    world = transform->GetMatrix() * world;
    current = transform->GetParent().value_or(entt::null);
  }
  return world;
}
