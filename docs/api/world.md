---
title: World
description: The container for the current level's scene, assets, physics, audio, entities, MapScript and particles.
sidebar:
  order: 2
---

```cpp
#include "world.h"
```

`World` owns everything that belongs to a level. The engine has one, `app.world`. Entities usually reach its parts through [GameContext](game-context.md) instead.

## Systems

| Accessor | Returns |
| --- | --- |
| `GetScene()` | [Scene](scene.md) |
| `GetAssets()` | [AssetSystem](asset-system.md) |
| `GetAudio()` | [AudioSystem](audio-system.md) |
| `GetEntities()` | [EntityWorld](entity.md#entityworld) |
| `GetGameContext()` | [GameContext](game-context.md) |
| `GetMapScript()` | [MapScriptSystem](map-script.md) |
| `GetParticles()` | [ParticleWorld](particle-world.md) |

The [CollisionWorld](collision-world.md) is reached through `GetGameContext().collision`.

## Maps

```cpp
bool LoadMap(const char* mapName);
void QueueMapLoad(const std::string& mapName);
const std::string& GetCurrentMapName() const;
uint64_t GetLevelGeneration() const;
```

| Function | |
| --- | --- |
| `LoadMap` | loads at once. Clears the level, creates every entity, links MapScript, spawns the player. Returns false and keeps the current level if the file can't be loaded. Prefer `EngineLoadMap`, which adds the loading frame and GPU upload. |
| `QueueMapLoad` | loads at the end of the next `Update`. Safe from inside entity code. Under the engine, queued loads go through `EngineTick` with a loading frame. |
| `GetLevelGeneration` | counts successful loads. Compare it to notice a level change. |

## Pause

```cpp
void SetPaused(bool paused);
bool IsPaused() const;
```

Stops entity systems and physics and pauses audio. `EngineSetPaused` calls this.

## Entity classes

```cpp
void RegisterEntityClass(EntityClass entityClass);
void SetPlayerClassName(const std::string& className);
const std::string& GetPlayerClassName() const;
```

The `Engine*` registration functions forward here.

## Update

```cpp
bool Init(Camera* mainCamera = nullptr, InputState* input = nullptr);
void Shutdown();
void Update(float dt);
void FixedUpdate(float fixedDt);
```

Called by the engine. `FixedUpdate` runs the fixed-step system phases with the physics step between `PrePhysics` and `PostPhysics`. `Update` runs the frame phases, delivers MapScript events after `Animation`, frees destroyed entities, ticks particles and resolves post processing.
