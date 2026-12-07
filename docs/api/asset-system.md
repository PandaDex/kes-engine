---
title: AssetSystem
description: Loading and caching meshes, models, materials, shaders, animations and environments.
sidebar:
  order: 8
---

```cpp
#include "asset_system.h"
```

Loads assets by content-relative path and caches them by path. Reach it with `game->assets` or `World::GetAssets()`.

A file that fails to load is logged once and returns 0 from then on, until `Clear()`. Calling a `Load*` function every frame is cheap.

Sounds are loaded by [AudioSystem](audio-system.md), particle systems by [ParticleWorld](particle-world.md), and textures by the renderer when a material uses them.

## Loading

| Function | Returns | File |
| --- | --- | --- |
| `LoadModel(path)` | `ModelHandle` | `.kmodel` |
| `LoadMesh(path)` | `MeshHandle` | a `.kmodel`'s geometry as one mesh |
| `LoadMaterial(path)` | `MaterialHandle` | `.mat`, plus its physics material |
| `LoadPhysicsMaterial(path)` | `PhysicsMaterialHandle` | `.physmat` |
| `LoadShader(path)` | `ShaderHandle` | `.shader` |
| `LoadAnimationClip(path)` | `AnimationClipHandle` | `.kanim` |
| `LoadAnimBlendTree(path)` | `AnimBlendTreeHandle` | `.ag` |
| `LoadAnimationGraph(path)` | `AnimationGraphHandle` | `.kagraph` (older format) |
| `LoadEnvironment(path)` | `EnvironmentHandle` | `.kenv` |

All take `const char*` and return 0 on failure.

## Access

| Function | Returns |
| --- | --- |
| `GetModel(handle)` | `const KModelData*` |
| `GetMesh(handle)` | `const MeshData*` |
| `GetMaterial(handle)` | `const MaterialData*` |
| `GetShader(handle)` | `const ShaderData*` |
| `GetAnimationClip(handle)` | `const AnimationClipData*` |
| `GetAnimBlendTree(handle)` | `const AnimBlendTreeData*` |
| `GetAnimationGraph(handle)` | `const AnimationGraphData*` |
| `GetEnvironment(handle)` | `const EnvironmentFileData*` |
| `GetPhysicsMaterial(handle)` | `const PhysicsMaterialData&`, defaults for 0 |
| `GetMaterialPhysics(materialHandle)` | the material's physics material, or defaults |

Pointers stay valid while more assets load. `Clear()` invalidates everything.

## Creating assets in code

```cpp
MeshHandle CreateMesh(MeshData mesh);
bool UpdateMesh(MeshHandle handle, MeshData mesh);
MeshHandle CreateCubeMesh();
MaterialHandle CreateMaterial(const MaterialData& material);
ShaderHandle CreateShader(const ShaderData& shader);
```

`UpdateMesh` replaces a created mesh in place; the renderer re-uploads it.

## Other

| Function | |
| --- | --- |
| `Clear()` | forgets everything. Done on map load. |
| `GetGeneration()` | changes on `Clear()` |
| `GetMeshCount()`, `GetModelCount()`, `GetMaterialCount()` | handles run from 1 to count - 1 |
