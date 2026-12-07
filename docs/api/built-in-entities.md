---
title: Built-in entities
description: C++ API of the engine's entity classes. Map keys are listed in the reference.
sidebar:
  order: 5
---

Map keys, inputs and outputs of these classes are in [Built-in entities](../reference/entities.md). This page covers what game code can call. Each class is in `engine/ent_<name>.h`.

## EnginePlayerEntity

`ent_player.h`. The default first-person player. Derive from it or replace it.

```cpp
explicit EnginePlayerEntity(InputState& input);
```

| Function | |
| --- | --- |
| `SetMovementMode(PlayerMovementMode)`, `GetMovementMode()` | `Walking`, `Flying`, `Noclip` |
| `bool IsGrounded() const` | |
| `const Vector3& GetVelocity() const` | |
| `Vector3 GetEyePosition() const` | |
| `SetMoveSpeed(float)`, `GetMoveSpeed()` | m/s, default 4 |
| `SetSprintSpeed(float)` | default 7 |
| `SetFlySpeed(float)` | default 6 |
| `SetJumpHeight(float)` | meters, default 1.1 |
| `SetGravity(float)` | m/s², default 20 |
| `SetMouseLookScale(float)` | radians per mouse count, default 0.0035. Player sensitivity multiplies it. |
| `SetStickLookSpeed(float)` | radians per second at full tilt, default 3 |

Protected, for subclasses:

| Member | |
| --- | --- |
| `InputState& input` | |
| `void StepWalking(float dt)`, `void UpdateFlying(float dt)`, `void UpdateLook(float dt)` | the movement steps |
| `void MoveWithCollision(const Vector3& delta)` | slide-move the capsule |
| `Vector3 GetForward() const`, `Vector3 GetWishDirection(bool includeVertical) const` | |
| `groundAcceleration` (50), `airAcceleration` (8), `groundDeceleration` (40) | m/s² |
| `stepHeight` (0.4), `maxSlopeCos` (0.7, about 45°), `eyeOffset` (0.7) | |
| `colliderRadius` (0.35), `colliderHalfHeight` (0.55) | a 1.8 m capsule |
| `fallRespawnDepth` (200) | meters below spawn that count as falling out of the map |
| `ColliderHandle collider` | |

`Position` is the center of the capsule.

## SkinnedModelEntity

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
| `bool GetSocketModelMatrix(name, float out[16]) const` | socket in model space, current pose |
| `SetChildAnimation(child, path)` | clip or graph on an attached child model; empty = bind pose |
| `SetChildAnimFloat`, `SetChildAnimBool`, `SetChildAnimInt`, `SetChildAnimTrigger` | `(child, name, value)` |
| `ModelHandle GetModelHandle() const` | |
| `GetCurrentAnimationClipPath()`, `GetCurrentAnimationTime()`, `GetCurrentAnimationFrame()` | |

The child functions apply to every child with that name, nested ones included, and return false when there is none.

## LightEntity

`ent_light.h`.

```cpp
LightEntity(LightType type = LightType::Point);
```

`SetPosition(x, y, z)`, `SetRotation(pitch, yaw, roll)`, `SetColor(r, g, b)`, `SetIntensity(float)`, `SetRange(float)`, `SetSpotAngle(float)`, `SetActive(bool)`.

## CameraEntity

`ent_camera.h`.

| Function | |
| --- | --- |
| `SetActive(bool)`, `IsActive()` | make it the view |
| `SetPlayerControlled(bool)`, `IsPlayerControlled()` | |
| `ApplyToCamera(Camera&) const`, `SetFromCamera(const Camera&)` | copy to / from a `Camera` |
| `SetWorldPose(position, rotation)` | |

`game->SetActiveCameraByTag(tag)` switches by name.

## AudioSourceEntity

`ent_audio_source.h`.

```cpp
AudioSourceEntity(const char* soundFile = nullptr, bool spatial = true);
```

`SetSoundFile`, `SetVolume`, `SetPitch`, `SetAttenuation`, `SetLoop`, `SetSpatial`, `SetPosition`, `Play()`, `Stop()`, `IsPlaying()`.

## BrushEntity

`ent_brush.h`. `SetVisible(bool)`, `SetSolid(bool)`.

## ParticleSystemEntity

`ent_particle_system.h`. `Activate(bool reset = true)`, `Deactivate()`, `SetUserFloat(name, value)`, `GetInstance()` for the [ParticleSystemInstance](particle-world.md#particlesysteminstance).

## DecalEntity

`ent_decal.h`. `SetMaterialPath(path)`.
