#include "entity_world.h"
#include <algorithm>
#include "engine_configuration.h"
#include "ent_audio_source.h"
#include "ent_brush.h"
#include "ent_camera.h"
#include "ent_decal.h"
#include "ent_fog_volume.h"
#include "ent_light.h"
#include "ent_particle_system.h"
#include "ent_player.h"
#include "ent_post_process_volume.h"
#include "ent_skinned_model.h"
#include "ent_skybox.h"
#include "ent_trigger.h"
#include "ent_water_volume.h"
#include "game_context.h"
#include "logger.h"
#include "map_script.h"
#include "profiler.h"
#include "text_parse_utils.h"

EntityWorld::EntityWorld()
{
    ecs.OnRemove<EntityInfoComponent>([this](EcsWorld&, EntityHandle entity, EntityInfoComponent& info)
        {
            const auto it = byGuid.find(info.guid);
            if (it != byGuid.end() && it->second == entity)
                byGuid.erase(it); });
    ResetClasses();
    RegisterEngineSystems(systems);
}

EntityWorld::~EntityWorld()
{
    DestroyAll();
}

void EntityWorld::ResetClasses()
{
    classes.Clear();
    RegisterEntityTypes(classes);
    classes.AddClass({ ENGINE_DEFAULT_PLAYER_CLASS_NAME, false, { std::string(PlayerComponent::ComponentName) }, {} });
    for (const EntityClass& entityClass : extraClasses)
        classes.AddClass(entityClass);
    classes.AddOptionalComponent(GravityComponent::ComponentName);
    InstallDestroyHooks();
}

void EntityWorld::AddClass(EntityClass entityClass)
{
    classes.AddClass(entityClass);
    for (EntityClass& existing : extraClasses)
    {
        if (existing.name == entityClass.name)
        {
            existing = std::move(entityClass);
            return;
        }
    }
    extraClasses.push_back(std::move(entityClass));
}

// Hooks stay on the pools, so each component type gets one only once.
void EntityWorld::InstallDestroyHooks()
{
    for (size_t i = 0; i < classes.GetComponentCount(); ++i)
    {
        const ComponentType& type = classes.GetComponent(i);
        if (type.installDestroyHook && hookedComponents.insert(type.id).second)
            type.installDestroyHook(ecs, &game);
    }
}

EntityHandle EntityWorld::Create(const Vector3& position, const Vector3& rotation, std::string_view name)
{
    const EntityHandle entity = ecs.Create();
    ecs.Add(entity, TransformComponent{ position, rotation });
    EntityInfoComponent info;
    do
        info.guid = Guid::Generate();
    while (byGuid.count(info.guid) != 0);
    if (!name.empty())
        info.tags.emplace_back(name);
    byGuid[info.guid] = entity;
    ecs.Add(entity, std::move(info));
    return entity;
}

EntityHandle EntityWorld::Spawn(const EntitySpawnDesc& desc)
{
    KES_ZONE_FN(ENTITIES);
    const EntityClass* entityClass = classes.FindClass(desc.className);
    if (!entityClass)
        return {};
    const EntityHandle entity = Create(desc.position, desc.rotation, desc.name);
    if (desc.guid.IsValid())
        SetGuid(entity, desc.guid);

    EntityKeyValues keys;
    keys.reserve(desc.keys.size());
    std::vector<const std::string*> tagLists;
    for (const auto& [key, value] : desc.keys)
    {
        if (key == "Tags")
            tagLists.push_back(&value);
        else
            keys.emplace_back(key, value);
    }
    // Tags on the map replace the class default, like any other key.
    if (tagLists.empty())
    {
        for (const auto& [key, value] : entityClass->defaults)
        {
            if (key == "Tags")
                tagLists.push_back(&value);
        }
    }
    EntityInfoComponent* info = ecs.Get<EntityInfoComponent>(entity);
    info->className = desc.className;
    for (const std::string* list : tagLists)
    {
        for (const std::string& tag : textparse::SplitList(*list))
            info->tags.push_back(tag);
    }
    if (desc.geometry)
        ecs.Add(entity, MapGeometryComponent{ *desc.geometry });

    if (!classes.Spawn(ecs, entity, desc.className, keys))
    {
        byGuid.erase(info->guid);
        ecs.Destroy(entity);
        return {};
    }
    ecs.Suspend(entity);
    pendingStart.push_back(entity);
    return entity;
}

void EntityWorld::StartPending()
{
    KES_ZONE_FN(WORLD);
    ++updating;
    // OnSpawn may spawn more: the list is swapped out first.
    for (int guard = 0; !pendingStart.empty() && guard < 64; ++guard)
    {
        std::vector<EntityHandle> starting;
        starting.swap(pendingStart);
        // Suspended until its own OnSpawn ran, so a key set from an earlier OnSpawn doesn't fire OnKeysChanged first.
        // Lookups still find the rest of the batch.
        for (const EntityHandle entity : starting)
        {
            RunHook(entity, &ComponentType::onSpawn);
            ecs.Resume(entity);
        }
    }
    --updating;
}

void EntityWorld::RunPhase(SystemPhase phase, float dt)
{
    if (phase == SystemPhase::Think)
        ++tick;
    ++updating;
    systems.RunPhase(phase, ecs, { game, dt, tick });
    --updating;
}

void EntityWorld::Flush()
{
    if (updating > 0)
        return;
    KES_ZONE_FN(WORLD);
    ++updating;
    ecs.Flush();
    --updating;
}

void EntityWorld::Destroy(EntityHandle entity)
{
    ecs.Destroy(entity);
}

void EntityWorld::DestroyAll()
{
    KES_ZONE_FN(WORLD);
    ++updating;
    const bool destroyed = ecs.DestroyAll();
    --updating;
    if (!destroyed)
        return;
    byGuid.clear();
    colliderOwners.clear();
    pendingStart.clear();
}

void EntityWorld::Teleport(EntityHandle entity, const Vector3& position)
{
    TransformComponent* transform = ecs.Get<TransformComponent>(entity);
    if (!transform)
        return;
    transform->position = position;
    RunHook(entity, &ComponentType::onTeleport);
}

bool EntityWorld::ApplyKey(EntityHandle entity, std::string_view key, const std::string& value)
{
    if (!classes.ApplyKey(ecs, entity, key, value))
        return false;
    if (!ecs.IsSuspended(entity))
        RunHook(entity, &ComponentType::onKeysChanged);
    return true;
}

bool EntityWorld::ApplyKeys(EntityHandle entity, const EntityKeyValues& keys)
{
    bool applied = false;
    for (const auto& [key, value] : keys)
        applied = classes.ApplyKey(ecs, entity, key, value) || applied;
    if (applied && !ecs.IsSuspended(entity))
        RunHook(entity, &ComponentType::onKeysChanged);
    return applied;
}

void EntityWorld::RunHook(EntityHandle entity, ComponentType::Hook ComponentType::* hook)
{
    for (size_t i = 0; i < classes.GetComponentCount() && ecs.IsAlive(entity); ++i)
    {
        const ComponentType& type = classes.GetComponent(i);
        if (!(type.*hook))
            continue;
        if (void* component = type.get(ecs, entity))
            (type.*hook)(component, { ecs, game, entity });
    }
}

Vector3 EntityWorld::GetPosition(EntityHandle entity) const
{
    const TransformComponent* transform = ecs.Get<TransformComponent>(entity);
    return transform ? transform->position : Vector3{};
}

Vector3 EntityWorld::GetRotation(EntityHandle entity) const
{
    const TransformComponent* transform = ecs.Get<TransformComponent>(entity);
    return transform ? transform->rotation : Vector3{};
}

EntityHandle EntityWorld::FindByGuid(const Guid& guid) const
{
    const auto it = byGuid.find(guid);
    return it != byGuid.end() && ecs.IsAlive(it->second) ? it->second : EntityHandle{};
}

EntityHandle EntityWorld::FindByTag(std::string_view tag) const
{
    for (auto [entity, info] : const_cast<EcsWorld&>(ecs).QueryAll<const EntityInfoComponent>())
    {
        if (info.HasTag(tag))
            return entity;
    }
    return {};
}

Guid EntityWorld::GetGuidEvenIfDying(EntityHandle entity)
{
    const EntityInfoComponent* info = ecs.GetDying<EntityInfoComponent>(entity);
    return info ? info->guid : Guid{};
}

Guid EntityWorld::GetGuid(EntityHandle entity) const
{
    const EntityInfoComponent* info = ecs.Get<EntityInfoComponent>(entity);
    return info ? info->guid : Guid{};
}

const char* EntityWorld::GetName(EntityHandle entity) const
{
    const EntityInfoComponent* info = ecs.Get<EntityInfoComponent>(entity);
    return info ? info->GetName() : "<gone>";
}

bool EntityWorld::HasTag(EntityHandle entity, std::string_view tag) const
{
    const EntityInfoComponent* info = ecs.Get<EntityInfoComponent>(entity);
    return info && info->HasTag(tag);
}

bool EntityWorld::SetGuid(EntityHandle entity, const Guid& guid)
{
    EntityInfoComponent* info = ecs.Get<EntityInfoComponent>(entity);
    if (!info || !guid.IsValid())
        return false;
    const auto it = byGuid.find(guid);
    if (it != byGuid.end())
        return it->second == entity;
    byGuid.erase(info->guid);
    info->guid = guid;
    byGuid[guid] = entity;
    return true;
}

void EntityWorld::SetColliderOwner(ColliderHandle collider, EntityHandle entity)
{
    if (collider != 0)
        colliderOwners[collider] = entity;
}

void EntityWorld::ClearColliderOwner(ColliderHandle collider)
{
    colliderOwners.erase(collider);
}

EntityHandle EntityWorld::FindColliderOwner(ColliderHandle collider) const
{
    const auto it = colliderOwners.find(collider);
    return it != colliderOwners.end() && ecs.IsAlive(it->second) ? it->second : EntityHandle{};
}

void EntityWorld::FireOutput(EntityHandle source, std::string_view output, EntityHandle activator, std::string_view value)
{
    if (game && game->mapScript)
        game->mapScript->FireOutput(source, output, activator, value);
}

void RegisterEngineSystems(SystemScheduler& systems)
{
    RegisterCoreSystems(systems);
    RegisterPlayerSystems(systems);
    RegisterTriggerSystems(systems);
    RegisterModelSystems(systems);
    RegisterBrushSystems(systems);
    RegisterWaterSystems(systems);
    RegisterParticleSystemSystems(systems);
    RegisterCameraSystems(systems);
    RegisterLightSystems(systems);
    RegisterDecalSystems(systems);
    RegisterFogSystems(systems);
    RegisterPostProcessVolumeSystems(systems);
    RegisterSkyboxSystems(systems);
    RegisterAudioSourceSystems(systems);
}
