---
title: CollisionWorld
description: Static colliders, rigid bodies, ray casts, overlap tests and the capsule mover.
sidebar:
  order: 9
---

```cpp
#include "collision_world.h"
```

Physics on Box3D. Reach it with `game->collision`. The world steps it after the entities' `FixedUpdate`. See the [Physics guide](../guides/physics.md).

## Types

```cpp
using ColliderHandle = uint32_t;

enum class ColliderType { Box, Sphere, Capsule, Convex };
enum class ColliderMotion { Static, Kinematic, Dynamic };
```

### RigidBodyDesc

| Field | Default | |
| --- | --- | --- |
| `motion` | `Dynamic` | |
| `position` | 0 | |
| `rotation` | 0 | radians, as `Entity::Rotation` |
| `density` | 500 | kg/m³ |
| `friction` | 0.6 | |
| `restitution` | 0 | bounciness |
| `rollingResistance` | 0.1 | stops spheres rolling forever |

### RigidShape

One part of a compound body, in body space: `type`, `center`, `rotation` (quaternion x y z w), `halfExtents` (box), `radius` (sphere, capsule), `halfHeight` (capsule, along local Y).

### Convex hulls

```cpp
struct CollisionPlane { Vector3 normal; float dist; };   // dot(normal, p) == dist, normal points out
struct ConvexCollider { std::vector<CollisionPlane> planes; Vector3 boundsMin, boundsMax; };
```

## Static colliders

```cpp
ColliderHandle AddBox(const Vector3& position, const Vector3& halfExtents, bool isTrigger = false, const Vector3& offset = {});
ColliderHandle AddSphere(const Vector3& position, float radius, bool isTrigger = false, const Vector3& offset = {});
ColliderHandle AddCapsule(const Vector3& position, float radius, float halfHeight, bool isTrigger = false,
                          const Vector3& offset = {}, ColliderMotion motion = ColliderMotion::Static);
ColliderHandle AddConvex(const Vector3& position, const std::vector<CollisionPlane>& planes,
                         const Vector3& boundsMin, const Vector3& boundsMax, bool isTrigger = false);
```

`AddCapsule` is vertical. Give a character's capsule `Kinematic` motion so it pushes dynamic bodies.

## Rigid bodies

```cpp
ColliderHandle AddRigidBox(const Vector3& halfExtents, const Vector3& offset, const RigidBodyDesc& desc);
ColliderHandle AddRigidSphere(float radius, const Vector3& offset, const RigidBodyDesc& desc);
ColliderHandle AddRigidHulls(const std::vector<ConvexCollider>& hulls, const RigidBodyDesc& desc);
ColliderHandle AddRigidShapes(const std::vector<RigidShape>& shapes, const RigidBodyDesc& desc);
```

## Managing bodies

| Function | |
| --- | --- |
| `bool Remove(handle)` | |
| `bool Exists(handle) const` | |
| `void SetActive(handle, bool active)` | take out of / back into the simulation |
| `bool GetMotion(handle, ColliderMotion& out) const` | |
| `void SetPosition(handle, position)` | teleport; stops a dynamic body |
| `void SetTargetPosition(handle, position, timeStep)` | kinematic: reach `position` over `timeStep`, pushing what it meets |
| `void SetTargetPose(handle, parentPosition, parentRotation, localPosition, localRotation[4], timeStep)` | place at parent × local. Kinematic bodies move there over `timeStep`; others teleport. |
| `Vector3 GetWorldPosition(handle) const` | |
| `bool GetBodyPose(handle, alpha, Vector3& outPosition, Vector3& outRotation) const` | a dynamic body's pose between the last two steps; pass `game->fixedStepAlpha` |
| `void ApplyImpulse(handle, impulse)` | |
| `void SetLinearVelocity(handle, velocity)`, `Vector3 GetLinearVelocity(handle) const` | |

## Queries

| Function | |
| --- | --- |
| `bool Raycast(const Ray& ray, RaycastHit& outHit, const RaycastQuery& query = {}) const` | closest hit |
| `size_t RaycastAll(const Ray& ray, std::vector<RaycastHit>& outHits, const RaycastQuery& query = {}) const` | every hit |
| `bool CheckBox(position, halfExtents, ignore = 0) const` | overlap with a solid body |
| `bool CheckSphere(position, radius, ignore = 0) const` | |
| `bool CheckCapsule(position, radius, halfHeight, ignore = 0) const` | |
| `CollisionHit SweepCapsule(from, to, radius, halfHeight, ignore = 0) const` | first contact along a move |
| `Vector3 MoveCapsule(position, delta, radius, halfHeight, ignore = 0) const` | moves and slides a capsule; returns the new position. Dynamic bodies don't block it. |

Triggers don't count in overlap tests and only appear in rays with `includeTriggers`. A ray that starts inside a shape hits it at distance 0.

```cpp
struct Ray { Vector3 origin; Vector3 direction; };
struct RaycastQuery { float maxDistance = 1000.0f; ColliderHandle ignore = 0; bool includeTriggers = false; };
struct RaycastHit { bool hit; ColliderHandle other; ColliderType type; Vector3 point; Vector3 normal; float distance; };
struct CollisionHit { bool hit; ColliderHandle other; Vector3 normal; float fraction; };
```

## Engine-driven

`Step(timeStep)` and `Clear()` are called by the world.
