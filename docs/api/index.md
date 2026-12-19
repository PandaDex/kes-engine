---
title: API overview
description: How the C++ API is organized, where things live, and the conventions it follows.
sidebar:
  order: 0
---

The engine's public API is a set of headers in `engine/`. There are no namespaces and no separate include folder: add the engine target as a link dependency and include headers by name.

```cpp
#include "engine.h"   // EngineApp, lifecycle, and most of the headers below
```

The engine owns the main loop and every system. Game code runs in two places:

- `main()`: register classes and callbacks on `EngineApp`, then run the loop.
- **Entities**: everything after startup. An entity reaches the rest of the engine through its `game` pointer, a [GameContext](game-context.md).

## Pages

| Page | Header | |
| --- | --- | --- |
| [Engine](engine.md) | `engine.h` | `EngineApp`, startup, the loop, maps, input modes, pause |
| [World](world.md) | `world.h` | owner of the level's systems |
| [GameContext](game-context.md) | `game_context.h` | what an entity sees of the engine |
| [Entities (ECS)](entity.md) | `entity_world.h` | entities, components, queries and systems |
| [Built-in entities](built-in-entities.md) | `ent_*.h` | the player, models, lights and other engine entities |
| [MapScript](map-script.md) | `map_script.h` | output → input links |
| [Scene](scene.md) | `scene.h` | render objects, lights, decals, sky, fog, post processing |
| [AssetSystem](asset-system.md) | `asset_system.h` | loading and caching assets |
| [CollisionWorld](collision-world.md) | `collision_world.h` | colliders, rigid bodies, queries |
| [AudioSystem](audio-system.md) | `audio_system.h` | sounds, music, streams, spatial audio |
| [ParticleWorld](particle-world.md) | `particle_world.h`, `particle_sim.h` | spawning and controlling particle systems |
| [Input](input.md) | `input.h` | actions, raw input, rebinding, rumble |
| [UiSystem](ui-system.md) | `ui_system.h` | HTML/CSS UI |
| [GameSettings](game-settings.md) | `game_settings.h` | player settings |
| [Localization](localization.md) | `localization.h` | translations |
| [Camera and window](camera-and-window.md) | `camera.h`, `window.h` | camera math, display queries |
| [Math](math.md) | `engine_types.h` | vectors and transforms |
| [Utilities](utilities.md) | various | logging, debug messages, command line, paths, GUIDs, INI files, crash reporter, profiler |

## Conventions

**Units and axes.** Meters, seconds, radians. Y is up, the coordinate system is left-handed. `Rotation` vectors are `{ pitch, yaw, roll }`. Colours are linear 0-1 floats, often `float[3]`.

**Handles.** Assets, colliders, voices, particle systems and scene objects are referred to by integer handles (`ModelHandle`, `ColliderHandle`, `AudioVoiceId`, ...). 0 is always "none" or "failed". Handles stay valid until the object is removed or the level is cleared.

**Paths.** Asset paths are relative to the content root and use forward slashes: `"meshes/crate.mdl"`.

**Failure.** Functions that can fail return `bool` or a 0 handle and log why. They don't throw.

**Threads.** Everything runs on the main thread unless a function says otherwise. On-screen debug messages and logging are safe from any thread.

**Lifetime.** Pointers into containers (`Scene::FindObject`, `ParticleWorld::Find`, ...) are valid until the next call that adds or removes items. Look them up again rather than keeping them across frames.

**Stability.** The engine is in beta. Signatures still change between versions.
