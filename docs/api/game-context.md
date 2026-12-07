---
title: GameContext
description: The entity's view of the engine, reached through Entity::game.
sidebar:
  order: 3
---

```cpp
#include "game_context.h"
```

Every entity has `GameContext* game`. It points at the world's systems so entities don't need globals.

## Fields

| Field | Type | |
| --- | --- | --- |
| `world` | `World*` | |
| `scene` | `Scene*` | render objects, lights, sky, post processing |
| `assets` | `AssetSystem*` | |
| `audio` | `AudioSystem*` | |
| `collision` | `CollisionWorld*` | physics |
| `entities` | `EntityManager*` | |
| `mapScript` | `MapScriptSystem*` | |
| `particles` | `ParticleWorld*` | |
| `input` | `InputState*` | |
| `mainCamera` | `Camera*` | |
| `fixedStepAlpha` | `float` | how far this frame is between the last two fixed steps, 0-1. For smooth drawing of physics bodies. |

## Functions

```cpp
void Play2DSound(const char* soundFile, float volume = 1.0f, float pitch = 1.0f);
void Play3DSound(const char* soundFile, const Vector3& location, float attenuation,
                 float volume = 1.0f, float pitch = 1.0f);
```

Fire-and-forget sounds. Use `audio` directly to control them afterwards.

```cpp
bool LoadMap(const char* mapName);
```

Queues a map load.

```cpp
bool SetActiveCameraEntity(uint64_t entityId);
bool SetActiveCameraByTag(const std::string& tag);
CameraEntity* GetActiveCameraEntity();
bool IsCameraEntityActive(uint64_t entityId) const;
```

Switches the view to a `CameraEntity`.

```cpp
bool ExecuteCommand(const std::string& command, Entity* self = nullptr, Entity* other = nullptr);
```

Runs a command string as used by trigger keys: `game.LoadMap("...")`, `game.Play2DSound("...", volume, pitch)`, `game.SetActiveCamera("tag")`. Returns false for anything else.

```cpp
template<typename T> T* GetEntityOfClass();
template<typename T> T* GetEntityOfClassWithTag(const std::string& tag);
```

First live entity of type `T`, optionally with a tag. Shortcuts for the `EntityManager` versions.
