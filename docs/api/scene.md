---
title: Scene
description: Render objects, lights, decals, sky, fog, post-process layers and per-frame point lights.
sidebar:
  order: 7
---

```cpp
#include "scene.h"
```

The `Scene` is what the renderer draws. Entities add and update their objects here; the renderer reads it once a frame. Reach it with `game->scene` or `World::GetScene()`.

## Objects

```cpp
uint32_t CreateObject(const SceneObject& object);
bool RemoveObject(uint32_t id);
SceneObject* FindObject(uint32_t id);
std::vector<SceneObject>& GetObjects();
```

Removing an object moves the last one into its place, so the order of `GetObjects()` isn't stable.

### SceneObject

| Field | Default | |
| --- | --- | --- |
| `Transform transform` | | position, rotation (radians), scale |
| `MeshHandle mesh` | 0 | a single mesh |
| `ModelHandle model` | 0 | or a whole `.kmodel` |
| `MaterialHandle material` | 0 | 0 = engine default |
| `std::vector<MaterialHandle> slotMaterials` | | per material slot; missing or 0 uses `material` |
| `uint32_t skinMatrixCount`, `std::vector<float> skinMatrices` | | 16 floats per bone, up to 128 bones |
| `bool useWorldMatrix`, `float worldMatrix[16]` | false | use a matrix instead of `transform`. Keep `transform.position` in sync for sorting. |
| `bool active` | true | |
| `int forcedLod` | -1 | ≥ 0 pins a LOD |
| `OccluderMode occluder` | `Auto` | `Auto`, `Always`, `Never` |
| `bool occlusionCulled` | true | can be hidden by occluders |
| `bool receiveDecals` | true | |

## Lights

```cpp
uint32_t CreateLight(const Light& light);
bool RemoveLight(uint32_t id);
Light* FindLight(uint32_t id);
std::vector<Light>& GetLights();
```

### Light

| Field | Default | |
| --- | --- | --- |
| `LightType type` | `Point` | `Directional`, `Point`, `Spot` |
| `float color[3]` | 1 1 1 | |
| `float intensity` | 1 | |
| `float range` | 10 | meters |
| `float spotAngle` | 45 | full cone, degrees |
| `Transform transform` | | position, and rotation for the direction |
| `bool active` | true | |
| `bool castShadows` | false | |

```cpp
void SubmitPointLight(const ScenePointLight& light);
```

A shadowless point light for the current frame only, cleared at the start of every `World::Update`. For flashes and sparks. `ScenePointLight` has `position[3]`, `radius` and `color[3]` (already multiplied by intensity).

## Decals

```cpp
uint32_t CreateDecal(const Decal& decal);
bool RemoveDecal(uint32_t id);
Decal* FindDecal(uint32_t id);
const std::vector<Decal>& GetDecals() const;
```

### Decal

| Field | Default | |
| --- | --- | --- |
| `Transform transform` | | box center, rotation (projects along it like a spot light), scale = box size in meters |
| `MaterialHandle material` | 0 | |
| `float color[4]` | 1 1 1 1 | tint, alpha = opacity |
| `float normalStrength` | 1 | |
| `float angleFadeStart`, `angleFadeEnd` | 60, 80 | degrees |
| `float depthFade` | 0.25 | |
| `float fadeDistance` | 0 | 0 = never |
| `int32_t sortOrder` | 0 | |
| `uint32_t channels` | `DecalChannel_All` | `DecalChannel_BaseColor`, `_Normal`, `_Surface`, `_Emissive` |
| `bool active` | true | |

## Sky and fog

```cpp
SkySettings& GetSky();
FogSettings& GetFog();
```

Normally set by `SkyboxEntity` and `FogVolumeEntity`.

| SkySettings | Default |
| --- | --- |
| `topColor`, `horizonColor`, `bottomColor` | gradient colours |
| `sunColor`, `sunDirection`, `sunSize`, `sunIntensity` | sun disc |
| `horizonExponent` | 1.6 |
| `ambientIntensity` | 1 |
| `environment` | 0, or an `EnvironmentHandle` of a `.kenv` |
| `environmentRotation` | 0, degrees |
| `skyIntensity` | 1 |
| `active` | false |

| FogSettings | Default |
| --- | --- |
| `color` | 0.45 0.49 0.55 |
| `nearDistance`, `farDistance` | 6, 18 |
| `active` | false |

## Post processing

```cpp
PostProcessSettings& GetPostProcessDefaults();
PostProcessLayerId AddPostProcessLayer(const PostProcessLayer& layer);
PostProcessLayer* FindPostProcessLayer(PostProcessLayerId id);
bool RemovePostProcessLayer(PostProcessLayerId id);
void SubmitPostProcessLayer(const PostProcessLayer& layer);
const PostProcessSettings& GetPostProcess() const;
void ResetExposureAdaptation();
```

| Function | |
| --- | --- |
| `GetPostProcessDefaults` | the base settings layers apply over |
| `AddPostProcessLayer` | a layer that stays until removed, across map loads too |
| `SubmitPostProcessLayer` | a layer for this frame only |
| `GetPostProcess` | the resolved settings the renderer uses |
| `ResetExposureAdaptation` | snap eye adaptation on the next frame, after a cut or teleport |

```cpp
struct PostProcessLayer
{
    PostProcessSettings settings;
    uint32_t overrides = PostProcessOverride_All;   // PostProcessOverride_* bits
    int32_t priority = 0;
    float weight = 1.0f;
};
```

The fields of `PostProcessSettings` and their defaults are listed in [Post processing](../guides/post-processing.md#settings). Each has an override bit with the same name: `PostProcessOverride_BloomIntensity`, `PostProcessOverride_VignetteColor`, ...

## Other

| Function | |
| --- | --- |
| `GetParticles()` | particle render data, rebuilt every frame by `ParticleWorld` |
| `Clear()` | removes objects, lights and decals. Keeps post-process defaults and code layers. |
| `GetEntityOfClass<T>()`, `GetEntityOfClassWithTag<T>(tag)` | entity lookups, as on `GameContext` |
