---
title: Physics
description: Colliders, rigid bodies, ray casts, the character mover and triggers, built on Box3D.
sidebar:
  order: 9
---

Collision and rigid bodies run on [Box3D](https://github.com/erincatto/box3d). Box3D stays inside the engine; game code uses `CollisionWorld`, reached through `game->collision`.

The world steps physics in `FixedUpdate`, after the entities' own `FixedUpdate`, at 50 Hz by default. A paused world doesn't simulate.

## From the map

World brushes become static convex colliders automatically. Entities add their own:

| Entity | Physics keys |
| --- | --- |
| `BrushEntity` | `Solid`, `Dynamic`, `Density`, `Friction`, `Restitution`, `RollingResistance` |
| `SkinnedModelEntity`, `StaticMeshEntity` | the same, plus `Collider` (`Box` or `Sphere`, fitted to the mesh bounds) |
| `TriggerEntity` | a trigger volume, see below |

`Dynamic` makes the entity a simulated rigid body; without it the collider is static. A model without a `Collider` key uses the colliders saved in its `.mdl`: root colliders form its body, colliders on bones follow the animation as kinematic bodies.

Mass comes from `Density` (kg/m³, default 500) and the shape's volume.

`UseGravity` is unrelated: it only drops an entity onto what's below it, without a rigid body.

## Bodies from code

```cpp
CollisionWorld& physics = *game->collision;

RigidBodyDesc desc;
desc.position = Position;
desc.rotation = Rotation;
desc.density = 700.0f;
desc.friction = 0.5f;
ColliderHandle crate = physics.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

physics.ApplyImpulse(crate, { 0.0f, 5.0f, 0.0f });
```

| Motion | |
| --- | --- |
| `Static` | never moves |
| `Kinematic` | moves where it's told and pushes dynamic bodies out of the way |
| `Dynamic` | simulated |

Shapes: `AddRigidBox`, `AddRigidSphere`, `AddRigidHulls` (convex hulls) and `AddRigidShapes` (a compound of boxes, spheres and capsules). Static colliders without a body description: `AddBox`, `AddSphere`, `AddCapsule`, `AddConvex`. All of them return a `ColliderHandle`; `Remove(handle)` deletes it.

Moving bodies:

- `SetPosition` teleports and stops a dynamic body.
- `SetTargetPosition` / `SetTargetPose` move a kinematic body over a time step, so it pushes what it meets. Use these for doors, lifts and platforms.
- `ApplyImpulse`, `SetLinearVelocity`, `GetLinearVelocity` for dynamic bodies.
- `SetActive(handle, false)` takes a body out of the simulation without removing it.

### Drawing bodies smoothly

Physics steps at a fixed rate but frames don't. Interpolate between the last two steps when you draw a dynamic body:

```cpp
Vector3 position, rotation;
if (game->collision->GetBodyPose(crate, game->fixedStepAlpha, position, rotation))
{
    Position = position;
    Rotation = rotation;
}
```

## Queries

```cpp
Ray ray;
ray.origin = CameraGetPosition(*game->mainCamera);
ray.direction = CameraGetForward(*game->mainCamera);

RaycastQuery query;
query.maxDistance = 3.0f;
query.ignore = playerCollider;

RaycastHit hit;
if (game->collision->Raycast(ray, hit, query))
    GameLogf("Hit at %.2f m", hit.distance);
```

| Function | |
| --- | --- |
| `Raycast`, `RaycastAll` | first hit, or every hit along the ray. Triggers only with `includeTriggers`. A ray starting inside a shape hits it at distance 0. |
| `CheckBox`, `CheckSphere`, `CheckCapsule` | overlap tests against solid bodies |
| `SweepCapsule` | moves a capsule and reports the first contact |
| `CameraRaycast(camera, world, hit)` | ray from the camera's center (`camera.h`) |
| `CameraRaycastViewport(camera, aspect, uv, world, hit)` | ray through a point on screen, uv 0-1 |

## Character movement

`MoveCapsule(position, delta, radius, halfHeight, ignore)` moves a vertical capsule, slides it along what blocks it and pushes it out of overlaps. Dynamic bodies don't stop it; give the character a kinematic capsule (`AddCapsule(..., ColliderMotion::Kinematic)`) that follows it and it pushes them instead. This is what the player (`PlayerComponent`) does.

## Triggers

`TriggerEntity` is a brush volume that reports entities entering and leaving it.

| Key | |
| --- | --- |
| `Filter` | tag an entity needs to count. Default `Player`; empty counts every entity. |
| `OnEntityEnter`, `OnEntityExit` | an engine command, see below |

Outputs `OnStartTouch` and `OnEndTouch` fire with the entering entity as activator. Inputs `Enable`, `Disable`, `Toggle`.

The command keys take a small set of calls:

```txt
game.LoadMap("maps/level2.mapc")
game.Play2DSound("sounds/alarm.snd", 1.0, 1.0)
game.SetActiveCamera("intro_cam")
```

Prefer MapScript links for anything more than this.
