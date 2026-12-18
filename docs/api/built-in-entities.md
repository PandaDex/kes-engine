---
title: Built-in entities
description: Components of the engine's entity classes. Map keys are listed in the reference.
sidebar:
  order: 5
---

Map keys, inputs and outputs of these classes are in [Built-in entities](../reference/entities.md). This page covers the components game code can read and change. Each is in `engine/ent_<name>.h`; get one with `game->entities->Get<T>(entity)`.

| Class | Components |
| --- | --- |
| `EnginePlayerEntity` | `Player` |
| `PlayerStartEntity` | `PlayerStart` |
| `CameraEntity` | `Camera` |
| `LightEntity` | `Light` |
| `StaticMeshEntity`, `SkinnedModelEntity` | `Model`, `RigidBody`, `Occlusion` |
| `BrushEntity` | `Brush`, `RigidBody`, `Occlusion` |
| `TriggerEntity` | `Trigger` |
| `WaterVolumeEntity` | `WaterVolume` |
| `FogVolumeEntity` | `FogVolume` |
| `PostProcessVolumeEntity` | `PostProcessVolume` |
| `SkyboxEntity` | `Skybox` |
| `DecalEntity` | `Decal` |
| `AudioSourceEntity` | `AudioSource` |
| `ParticleSystemEntity` | `ParticleSystem` |
| `LogicRelayEntity` | `LogicRelay` |
| `LogicAutoEntity` | `LogicAuto` |

## PlayerComponent

`ent_player.h`. The default first-person player. The transform's position is the center of the capsule.

| Function | |
| --- | --- |
| `SetMovementMode(PlayerMovementMode)`, `GetMovementMode()` | `Walking`, `Flying`, `Noclip` |
| `bool IsGrounded() const` | |
| `const Vector3& GetVelocity() const` | |
| `Vector3 GetEyePosition() const` | |
| `ColliderHandle GetCollider() const` | |

Tuning fields:

| Field | Default |
| --- | --- |
| `moveSpeed`, `sprintSpeed`, `flySpeed` | 4, 7, 6 m/s |
| `jumpHeight` | 1.1 m |
| `gravity` | 20 m/s² |
| `groundAcceleration`, `airAcceleration`, `groundDeceleration` | 50, 8, 40 m/s² |
| `stepHeight` | 0.4 m |
| `maxSlopeCos` | 0.7, about 45° |
| `eyeOffset` | 0.7 m above the center |
| `colliderRadius`, `colliderHalfHeight` | 0.35, 0.55: a 1.8 m capsule |
| `mouseLookScale` | 0.0035 radians per mouse count. Player sensitivity multiplies it. |
| `stickLookSpeed` | 3 radians per second at full tilt |
| `fallRespawnDepth` | 200 m below spawn counts as falling out of the map |

Systems: `PlayerMovement` (Movement), `PlayerCollider` (PrePhysics), `Player` (Update: look, flying, camera).

## ModelComponent

`ent_skinned_model.h`. Models, animated or static.

| Function | |
| --- | --- |
| `SetModelPath(path)`, `GetModelPath()` | |
| `SetMaterialPath(path)`, `GetMaterialPath()` | |
| `SetSlotMaterialPath(slot, path)`, `GetSlotMaterialPath(slot)` | empty path removes the override |
| `SetScale(const Vector3&)`, `GetScale()` | |
| `SetAnimationClipPath(path)` | |
| `SetAnimationGraphPath(path)` | |
| `SetAnimFloat(name, value)`, `SetAnimBool`, `SetAnimInt` | graph parameters |
| `SetAnimTrigger(name)` | stays set until a transition using it fires |
| `bool IsRagdollActive() const` | |
| `bool GetSocketModelMatrix(name, float out[16]) const` | socket in model space, current pose |
| `SetChildAnimation(child, path)` | clip or graph on an attached child model; empty = bind pose |
| `SetChildAnimFloat`, `SetChildAnimBool`, `SetChildAnimInt`, `SetChildAnimTrigger` | `(child, name, value)` |
| `ModelHandle GetModelHandle() const` | |
| `GetCurrentAnimationClipPath()`, `GetCurrentAnimationTime()`, `GetCurrentAnimationFrame()` | |

The child functions apply to every child with that name, nested ones included, and return false when there is none.

## LightEntity: LightComponent

`ent_light.h`. `Light data` is copied to the scene light every frame (`Lights`, RenderSync): change `data.color`, `data.intensity`, `data.range`, `data.spotAngle`, `data.active`.

## CameraEntity: CameraComponent

`ent_camera.h`. `activateOnStart`, `playerControlled`. Switch the view with `game->SetActiveCamera(entity)` or `game->SetActiveCameraByTag(tag)`; `ApplyCameraEntity(entities, entity, camera)` copies an entity's pose to a `Camera`.

## AudioSourceComponent

`ent_audio_source.h`. `soundFile`, `volume`, `pitch`, `attenuation`, `loop`, `spatial`; `Play(game, ecs, entity)`, `Stop(game)`, `IsPlaying(game)`.

## BrushComponent

`ent_brush.h`. `SetVisible(context, bool)`, `SetSolid(context, bool)`, where `context` is `{ ecs, game, entity }`.

## ParticleSystemComponent

`ent_particle_system.h`. `Activate(context, bool reset)`, `SetUserFloat(game, name, value)`, `GetInstance(game)` for the [ParticleSystemInstance](particle-world.md#particlesysteminstance).

## DecalComponent

`ent_decal.h`. `Decal data` is copied to the scene every frame. `SetMaterialPath(game, path)`.

## TriggerComponent, WaterVolumeComponent

`GetOverlapCount()` and `SetEnabled(bool)` on triggers; `SetEnabled(context, bool)` and `splashCount` on water. `BuildWaterSurfaceMesh(size, spacing)` builds a water surface grid.
