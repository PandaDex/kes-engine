---
title: Entities (ECS)
description: EntityWorld, EcsWorld, handles, components, queries, systems and the class registry.
sidebar:
  order: 4
---

```cpp
#include "entity_world.h"   // EntityWorld, the core components, ecs_world.h, ecs_scheduler.h, ecs_reflection.h
```

See the [Entities guide](../guides/entities.md) for how the pieces fit together.

## EntityHandle

```cpp
struct EntityHandle
{
    uint32_t index;
    uint32_t generation;
    bool IsValid() const;
    uint64_t ToId() const;
    static EntityHandle FromId(uint64_t id);
};
```

`IsValid()` only tells a default (empty) handle apart; it stays true after the entity is destroyed. Use `EntityWorld::IsAlive()` to check that the entity still exists. A handle to a destroyed entity never refers to an entity that reuses its slot. Usable as a hash key.

## EntityWorld

The entities of a level, their systems and the lookups. Reached through `game->entities` or `World::GetEntities()`.

### Spawning and destroying

| Function | |
| --- | --- |
| `EntityHandle Spawn(const EntitySpawnDesc& desc)` | an entity of a registered class. Invalid for an unknown class or one that lists an unregistered component. `OnSpawn` runs before the next step; until then systems skip it and lookups find it. |
| `EntityHandle Create(position = {}, rotation = {}, name = {})` | an entity with only `TransformComponent` and `EntityInfoComponent` |
| `void Destroy(EntityHandle entity)` | hidden at once, freed at the end of the frame |
| `void Teleport(EntityHandle entity, const Vector3& position)` | moves it and calls its components' `OnTeleport` |
| `bool ApplyKey(EntityHandle entity, key, value)`, `bool ApplyKeys(EntityHandle entity, const EntityKeyValues&)` | map keys on a live entity, then `OnKeysChanged` on its components. False when no component took a key. |
| `bool IsAlive(EntityHandle entity) const` | |
| `size_t GetEntityCount() const` | |

```cpp
struct EntitySpawnDesc
{
    std::string className;
    std::string name;                     // also the first tag
    Guid guid;                            // invalid: a random one
    Vector3 position, rotation;
    EntityKeyValues keys;                 // "Tags" adds tags, replacing a class default
    const MapEntityGeometry* geometry;    // solid entities
};
```

### Lookup

| Function | |
| --- | --- |
| `T* Get<T>(EntityHandle entity)` | a component, or null |
| `EntityHandle FindFirst<T>()` | first entity with `T` |
| `EntityHandle FindFirstWithTag<T>(tag)` | first entity with `T` and the tag |
| `EntityHandle FindByTag(tag) const` | |
| `EntityHandle FindByGuid(const Guid& guid) const` | |
| `EntityHandle FindColliderOwner(ColliderHandle collider) const` | |
| `Vector3 GetPosition(entity) const`, `Vector3 GetRotation(entity) const` | |
| `Guid GetGuid(entity) const`, `const char* GetName(entity) const`, `bool HasTag(entity, tag) const` | |
| `Guid GetGuidEvenIfDying(entity)` | like `GetGuid`, also while the entity is being destroyed (its `OnDestroy`) |
| `bool SetGuid(EntityHandle entity, const Guid& guid)` | false if the GUID is invalid or taken |

### Other

| Function | |
| --- | --- |
| `void SetColliderOwner(ColliderHandle, EntityHandle)`, `void ClearColliderOwner(ColliderHandle)` | for components that make colliders, so triggers, water and gravity know whose a collider is |
| `void FireOutput(EntityHandle source, output, EntityHandle activator = {}, value = {})` | queues the MapScript links of an output |
| `EcsWorld& GetEcs()` | the component storage |
| `SystemScheduler& GetSystems()` | |
| `EntityClassRegistry& GetClasses()` | |
| `void AddClass(EntityClass entityClass)` | a class made in code; kept when the registry is rebuilt |

The world calls `StartPending()`, `RunPhase(phase, dt)` and `Flush()`. `IsUpdating()` is true inside a system, a hook or a flush.

## Core components

| Component | Fields |
| --- | --- |
| `TransformComponent` | `Vector3 position`, `Vector3 rotation` (radians, applied X, then Y, then Z) |
| `EntityInfoComponent` | `std::string className`, `Guid guid`, `std::vector<std::string> tags`; `HasTag`, `GetName` |
| `MapGeometryComponent` | `MapEntityGeometry geometry`, solid map entities |
| `GravityComponent` | added by the `UseGravity` key |
| `RigidBodyComponent` | `RigidBodyDesc desc` from the `RigidBody` keys |
| `OcclusionComponent` | `OccluderMode occluder`, `bool culled` |

```cpp
struct MapEntityGeometry
{
    Vector3 boundsMin, boundsMax;
    struct Mesh { MeshHandle mesh; MaterialHandle material; };
    std::vector<Mesh> meshes;
    std::vector<ConvexCollider> hulls;
};
```

In engine space, relative to the entity's position.

`kPlayerTag` is `"Player"`, the tag of the spawned player.

## EcsWorld

Component storage. One pool per component type.

| Function | |
| --- | --- |
| `EntityHandle Create()`, `void Destroy(EntityHandle)`, `bool IsAlive(EntityHandle) const` | |
| `T* Add<T>(EntityHandle, T value = {})` | replaces an existing one |
| `bool Remove<T>(EntityHandle)` | hidden at once, freed at `Flush` |
| `T* Get<T>(EntityHandle)`, `bool Has<T>(EntityHandle) const` | |
| `Query<Cs...>()`, `Query<Cs...>(With<...>{}, Without<...>{})` | rows of `[entity, components...]`; `const` components are read-only. Skips suspended entities. |
| `QueryAll<Cs...>()` | like `Query`, suspended entities included |
| `void Suspend(EntityHandle)`, `void Resume(EntityHandle)`, `bool IsSuspended(EntityHandle) const` | a suspended entity is left out of `Query`; `Get` and `Has` still find it. `EntityWorld` suspends spawned entities until `OnSpawn`. |
| `OnAdd<T>(hook)`, `OnRemove<T>(hook)` | `void(EcsWorld&, EntityHandle, T&)` |
| `void Flush()` | frees what was destroyed or removed, running remove hooks first |
| `bool DestroyAll()` | false, and nothing destroyed, inside a system or a component hook |

A component is any struct that starts with `K_COMPONENT(Name)`. Its id is a hash of the name.

## SystemScheduler

```cpp
struct SystemDesc
{
    std::string name;
    SystemPhase phase = SystemPhase::Update;
    SystemFunction run;                  // void(EcsWorld&, const SystemContext&)
    std::vector<std::string> after;      // systems of the same phase
    std::vector<std::string> before;
    std::optional<SystemAccess> access;  // unset: may touch everything
};

struct SystemContext { GameContext* game; float dt; uint64_t tick; };
```

| Function | |
| --- | --- |
| `bool Add(SystemDesc system)` | a known name replaces that system |
| `bool Remove(std::string_view name)`, `bool Has(std::string_view name) const` | |
| `std::vector<std::string> GetOrder(SystemPhase phase)` | |

Phases: `Think`, `Movement`, `PrePhysics`, `PostPhysics`, `Touch` (fixed step) and `Update`, `Animation`, `Transforms`, `RenderSync`, `AudioSync` (frame). When `access` is set, a debug build logs components the system touches without declaring them.

Engine systems: `Gravity`, `PlayerMovement`, `PlayerCollider`, `ModelBoneTargets`, `Triggers`, `Player`, `WaterVolumes`, `ParticleSystems`, `Models`, `DynamicBrushes`, `ActiveCamera`, `Lights`, `Decals`, `FogVolumes`, `PostProcessVolumes`, `Skybox`, `AudioSources`.

## EntityClassRegistry

Filled by the code `dec-gen` generates. Holds component types (keys, ports, hooks) and classes.

| Function | |
| --- | --- |
| `const EntityClass* FindClass(name) const`, `const ComponentType* FindComponent(name) const` | |
| `bool ApplyKey(EcsWorld&, EntityHandle, key, value) const` | a map key, without `OnKeysChanged`; `EntityWorld::ApplyKey` is the one for live entities |
| `int SendInput(std::string_view input, const EntityInput& call) const` | how many components took it |
| `bool HasInput(EcsWorld&, EntityHandle, input) const`, `bool HasOutput(...)` | |

```cpp
struct EntityClass
{
    std::string name;
    bool solid;
    std::vector<std::string> components;
    EntityKeyValues defaults;
};

struct EntityContext { EcsWorld& world; GameContext* game; EntityHandle self; T* Get<T>() const; };
struct EntityInput { EcsWorld& world; GameContext* game; EntityHandle self, caller, activator; std::string_view value; };
```
