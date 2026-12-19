---
title: Built-in entities
description: Every entity class the engine ships, with its map keys, inputs and outputs.
sidebar:
  order: 2
---

Defaults in parentheses. Keys from the shared base classes are listed once, under [Base classes](#base-classes).

## Base classes

| Base | Keys | Inputs |
| --- | --- | --- |
| `Targetname` | `targetname`: the entity's name, also its first tag. `Tags`: extra tags, separated by spaces or commas. | |
| `Angles` | `angles`: pitch yaw roll in degrees (`0 0 0`) | |
| `EnableDisable` | `StartDisabled` (0) | Enable, Disable, Toggle |
| `Kill` | | Kill |
| `RigidBody` | `Dynamic` (0), `Density` (500 kg/m³), `Friction` (0.6), `Restitution` (0), `RollingResistance` (0.1) | |
| `Occlusion` | `Occluder` (Auto / Always / Never), `OcclusionCulled` (1) | |

Every entity also takes `UseGravity`, which drops it onto the surface below without a rigid body.

## Geometry and models

### BrushEntity

Solid. Brush geometry owned by an entity, so it can move, hide or toggle. Bases: Targetname, RigidBody, Kill, Occlusion.

| Key | |
| --- | --- |
| `Solid` (1) | collide with the brushes |
| `Visible` (1) | render the brushes |

Inputs: Enable, Disable, Toggle, Show, Hide, EnableCollision, DisableCollision.

### SkinnedModelEntity, StaticMeshEntity

Point. A `.mdl`, animated or not. `StaticMeshEntity` is the same class without the animation keys. Bases: Targetname, Angles, RigidBody, Occlusion.

| Key | |
| --- | --- |
| `Model` | `.mdl` |
| `Material` | `.mat` for parts whose slot has no material |
| `Material.<slot>` | `.mat` for one material slot |
| `Scale` (`1 1 1`) | |
| `AnimGraph` | `.ag` animation graph |
| `AnimClip` | `.anim` to loop when there is no graph |
| `Collider` (none) | `Box` or `Sphere` fitted to the mesh bounds. Without it, the model's own colliders are used. |
| `ReceiveDecals` (default) | default: models without bones receive decals, animated ones don't |

## Lights and environment

### LightEntity

Point. Bases: Targetname, Angles, Kill.

| Key | |
| --- | --- |
| `Type` (Point) | Point, Spot, Directional |
| `Color` (`1 1 1`) | 0-1 |
| `Intensity` (1) | |
| `Range` (10) | meters, point and spot |
| `SpotAngle` (45) | full cone, degrees |
| `CastShadows` (default) | default: spot and directional cast shadows, point lights don't |

Inputs: TurnOn, TurnOff, Toggle, SetIntensity (float).

### SkyboxEntity

Point. Bases: Targetname, Angles.

| Key | |
| --- | --- |
| `Environment` | `.env` HDR sky. Replaces the gradient and lights the scene. |
| `EnvironmentRotation` (0) | degrees about the vertical axis |
| `SkyIntensity` (1) | background brightness of the environment |
| `TopColor` (`0.09 0.16 0.29`), `HorizonColor` (`0.52 0.62 0.78`), `BottomColor` (`0.03 0.03 0.05`) | gradient sky |
| `SunColor` (`1 0.94 0.82`), `SunSize` (2.5°), `SunIntensity` (1.15) | sun disc, drawn only |
| `HorizonExponent` (1.6) | |
| `AmbientIntensity` (1) | scales ambient light and reflections from the sky |
| `Active` (1) | |

### FogVolumeEntity

Solid. Fog while the camera is inside. Bases: Targetname, Kill.

| Key | |
| --- | --- |
| `Color` (`0.45 0.49 0.55`) | |
| `Near` (6), `Far` (18) | meters; fog blends in between |
| `Priority` (0) | higher wins when volumes overlap |
| `Active` (1) | |

Inputs: Enable, Disable, Toggle.

### PostProcessVolumeEntity

Solid. Bases: Targetname, Kill.

| Key | |
| --- | --- |
| `Unbound` (0) | apply everywhere, not only inside |
| `BlendDistance` (0) | meters outside the volume over which it fades in |
| `Priority` (0) | higher is applied over lower |
| `Weight` (1) | 0-1 |
| `Active` (1) | |

Every [post-process setting](../guides/post-processing.md#settings) is a key with the field's name in PascalCase (`BloomIntensity`, `VignetteColor`, `DepthOfFieldMaxBlur`, ...). Empty keys aren't overridden. `Tonemapper` is 0 ACES, 1 AgX, 2 Neutral, 3 Reinhard, 4 None.

Inputs: Enable, Disable, Toggle, SetWeight (float).

### DecalEntity

Point. Bases: Targetname, Angles.

| Key | |
| --- | --- |
| `Material` | `.mat`: base colour and alpha, normal and metallicRoughness textures |
| `Size` (`1 1 0.5`) | width, height, projection depth in meters |
| `Color` (`1 1 1`), `Opacity` (1) | tint |
| `NormalStrength` (1) | |
| `AngleFadeStart` (60), `AngleFadeEnd` (80) | degrees |
| `DepthFade` (0.25) | share of the depth faded at the front and back |
| `FadeDistance` (0) | camera distance where it has faded out; 0 = never |
| `SortOrder` (0) | higher draws over lower |
| `AffectBaseColor`, `AffectNormal`, `AffectSurface`, `AffectEmissive` (1) | channels |
| `Active` (1) | |

Inputs: Enable, Disable, Toggle, SetOpacity (float).

## Effects and sound

### ParticleSystemEntity

Point. Bases: Targetname, Angles.

| Key | |
| --- | --- |
| `System` | `.kfx` |
| `AutoActivate` (1) | start with the map |
| `Scale` (1) | uniform scale |
| `User.<name>` | initial value of a user parameter |

Inputs: Activate, Deactivate, Toggle, Restart, ClearParticles, SetUserParameter (string, `"Heat 2"`). Output: OnFinished.

### AudioSourceEntity

Point. Bases: Targetname, Kill.

| Key | |
| --- | --- |
| `Sound` | `.snd` |
| `Volume` (1), `Pitch` (1), `Attenuation` (1) | |
| `Loop` (0) | looping sounds start with the map |
| `AutoPlay` (0) | start with the map |
| `Spatial` (1) | 3D |
| `Occlusion` (1), `Reflections` (1) | Steam Audio |
| `Bus` (Effects) | Effects, Music, Ambient, Voice, Ui |

Inputs: Play, Stop, Toggle.

## Gameplay

### PlayerStartEntity

Point. Where the player spawns. Bases: Targetname, Angles.

### CameraEntity

Point. A camera the game can switch to. Bases: Targetname, Angles, Kill.

| Key | |
| --- | --- |
| `Active` (0) | becomes the active camera when the map starts |
| `PlayerControlled` (0) | |

Inputs: Activate, Deactivate. From code: `game->SetActiveCameraByTag("intro_cam")`.

### TriggerEntity

Solid. Bases: Targetname, EnableDisable, Kill.

| Key | |
| --- | --- |
| `Filter` (`Player`) | tag an entity needs to count; empty = every entity |
| `OnEntityEnter`, `OnEntityExit` | engine command: `game.LoadMap("...")`, `game.Play2DSound("...", volume, pitch)` or `game.SetActiveCamera("tag")` |

Outputs: OnStartTouch, OnEndTouch (activator = the entity).

### LogicRelayEntity

Point. Forwards a trigger, and can be switched off. Bases: Targetname, EnableDisable, Kill.

Inputs: Trigger, Enable, Disable, Toggle. Output: OnTrigger.

### LogicAutoEntity

Point. Bases: Targetname, Kill.

Output: OnMapSpawn, fired once after every map entity has started.
