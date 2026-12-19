#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "collision_world.h"
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "ecs_world.h"
#include "entity_components.h"
#include "guid.h"

struct GameContext;

struct EntitySpawnDesc
{
    std::string className;
    std::string name;
    Guid guid;
    Vector3 position = {};
    Vector3 rotation = {};
    EntityKeyValues keys;
    const MapEntityGeometry* geometry = nullptr;
};

class EntityWorld
{
public:
    EntityWorld();
    ~EntityWorld();
    EntityWorld(const EntityWorld&) = delete;
    EntityWorld& operator=(const EntityWorld&) = delete;

    void SetGameContext(GameContext* context) { game = context; }
    GameContext* GetGameContext() const { return game; }

    EcsWorld& GetEcs() { return ecs; }
    const EcsWorld& GetEcs() const { return ecs; }
    SystemScheduler& GetSystems() { return systems; }
    EntityClassRegistry& GetClasses() { return classes; }
    const EntityClassRegistry& GetClasses() const { return classes; }
    // Not while entities exist.
    void ResetClasses();
    void AddClass(EntityClass entityClass);

    // Systems skip it until StartPending ran its OnSpawn; lookups find it at once.
    EntityHandle Spawn(const EntitySpawnDesc& desc);
    EntityHandle Create(const Vector3& position = {}, const Vector3& rotation = {}, std::string_view name = {});
    void StartPending();
    bool HasPendingStart() const { return !pendingStart.empty(); }

    void RunPhase(SystemPhase phase, float dt);
    // Ignored while a system runs.
    void Flush();
    void Destroy(EntityHandle entity);
    void DestroyAll();
    bool IsAlive(EntityHandle entity) const { return ecs.IsAlive(entity); }
    size_t GetEntityCount() const { return ecs.GetEntityCount(); }
    bool IsUpdating() const { return updating > 0; }

    bool ApplyKey(EntityHandle entity, std::string_view key, const std::string& value);
    bool ApplyKeys(EntityHandle entity, const EntityKeyValues& keys);

    void Teleport(EntityHandle entity, const Vector3& position);
    Vector3 GetPosition(EntityHandle entity) const;
    Vector3 GetRotation(EntityHandle entity) const;

    EntityHandle FindByGuid(const Guid& guid) const;
    EntityHandle FindByTag(std::string_view tag) const;
    Guid GetGuid(EntityHandle entity) const;
    // Also while the entity is being destroyed, so outputs fired from OnDestroy find their links.
    Guid GetGuidEvenIfDying(EntityHandle entity);
    const char* GetName(EntityHandle entity) const;
    bool HasTag(EntityHandle entity, std::string_view tag) const;
    bool SetGuid(EntityHandle entity, const Guid& guid);

    template<EcsComponent T>
    T* Get(EntityHandle entity)
    {
        return ecs.Get<T>(entity);
    }
    template<EcsComponent T>
    const T* Get(EntityHandle entity) const
    {
        return ecs.Get<T>(entity);
    }
    template<EcsComponent T>
    EntityHandle FindFirst()
    {
        auto query = ecs.QueryAll<const T>();
        auto first = query.begin();
        return first != query.end() ? std::get<0>(*first) : EntityHandle{};
    }
    template<EcsComponent T>
    EntityHandle FindFirstWithTag(std::string_view tag)
    {
        for (auto [entity, component, info] : ecs.QueryAll<const T, const EntityInfoComponent>())
        {
            (void)component;
            if (info.HasTag(tag))
                return entity;
        }
        return {};
    }

    void SetColliderOwner(ColliderHandle collider, EntityHandle entity);
    void ClearColliderOwner(ColliderHandle collider);
    EntityHandle FindColliderOwner(ColliderHandle collider) const;

    void FireOutput(EntityHandle source, std::string_view output, EntityHandle activator = {}, std::string_view value = {});

private:
    void InstallDestroyHooks();
    void RunHook(EntityHandle entity, ComponentType::Hook ComponentType::* hook);

    EcsWorld ecs;
    SystemScheduler systems;
    EntityClassRegistry classes;
    std::vector<EntityClass> extraClasses;
    std::unordered_set<ComponentId> hookedComponents;
    GameContext* game = nullptr;
    std::vector<EntityHandle> pendingStart;
    std::unordered_map<Guid, EntityHandle, GuidHash> byGuid;
    std::unordered_map<ColliderHandle, EntityHandle> colliderOwners;
    uint64_t tick = 0;
    int updating = 0;
};

void RegisterEngineSystems(SystemScheduler& systems);
