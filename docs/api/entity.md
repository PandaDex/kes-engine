---
title: Entity
description: The Entity base class and the EntityManager that owns entities.
sidebar:
  order: 4
---

```cpp
#include "entity.h"
#include "entity_manager.h"
```

## Entity

Base class of every gameplay object. See the [Entities guide](../guides/entities.md) for how to use it.

### Fields

| Field | |
| --- | --- |
| `Vector3 Position` | meters |
| `Vector3 Rotation` | radians: pitch, yaw, roll |
| `std::vector<std::string> Tags` | the map name, `Tags` key values, and anything you add |

### Virtual functions

| Function | |
| --- | --- |
| `void Start()` | before the first update |
| `void Update(float dt)` | every frame |
| `void FixedUpdate(float fixedDt)` | every fixed step |
| `void Teleport(const Vector3& newPosition)` | moves the entity. Override to move colliders, lights and scene objects with it. |
| `bool ApplyProperty(const std::string& name, const std::string& value)` | a map key. Return true if handled; pass unknown keys to the base class. |
| `void ApplyMapGeometry(const MapEntityGeometry& geometry)` | solid entities only: their brush meshes and hulls, before `Start` |
| `bool OwnsCollider(ColliderHandle handle) const` | true for the entity's own colliders, so its built-in gravity ignores them |
| `void OnDestroy()` (protected) | once, when the entity is removed |

### Functions

| Function | |
| --- | --- |
| `uint64_t GetEntityId() const` | runtime id, unique for the session |
| `const Guid& GetGuid() const` | the editor's GUID for map entities, random for others |
| `bool HasTag(const std::string& tag) const` | |
| `void Destroy()` | marks it for removal at the end of the frame |
| `bool IsPendingDestroy() const` | |
| `void FireOutput(std::string_view output, Entity* activator = nullptr, std::string_view value = {})` (protected) | queues the MapScript links of an output |
| `static bool ApplyRigidBodyProperty(RigidBodyDesc& desc, const std::string& name, const std::string& value)` (protected) | parses `Dynamic`, `Density`, `Friction`, `Restitution`, `RollingResistance` |

`GameContext* game` (protected) is set before `Start`.

### MapEntityGeometry

```cpp
struct MapEntityGeometry
{
    Vector3 boundsMin, boundsMax;
    struct Mesh { MeshHandle mesh; MaterialHandle material; };
    std::vector<Mesh> meshes;
    std::vector<ConvexCollider> hulls;
};
```

In engine space, relative to the entity's `Position`.

### Constants

`kPlayerTag` is `"Player"`, the tag of the spawned player.

## EntityManager

Owns every live entity. Reached through `game->entities` or `World::GetEntities()`.

```cpp
template<typename T, typename... Args>
T* CreateEntity(Args&&... args);
```

Constructs `T` with `args`, assigns an id and a random GUID, and queues it to start before the next update. Returns a pointer owned by the manager.

### Lookup

| Function | |
| --- | --- |
| `template<typename T> T* GetEntityOfClass()` | first live `T` |
| `template<typename T> T* GetEntityOfClassWithTag(const std::string& tag)` | first live `T` with the tag |
| `Entity* GetEntityById(uint64_t id)` | |
| `Entity* GetEntityByGuid(const Guid& guid) const` | |
| `template<typename Func> void ForEachActive(Func&& func)` | calls `func(Entity&)` for each live entity |
| `bool SetEntityGuid(Entity& entity, const Guid& guid)` | false if the GUID is invalid or taken |

Lookups by class walk the list and `dynamic_cast` each entity. Entities pending destruction are skipped.

### Engine-driven

`StartPending()`, `Update(dt)`, `FixedUpdate(fixedDt)`, `DestroyPending()` and `DestroyAll()` are called by the world. `IsUpdating()` is true while the list is being iterated.
