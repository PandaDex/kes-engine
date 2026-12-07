---
title: ParticleWorld
description: Spawning, finding and controlling particle systems from code.
sidebar:
  order: 11
---

```cpp
#include "particle_world.h"
```

Every live particle system of the world. Reach it with `game->particles` or `World::GetParticles()`. Systems are ticked once a frame after the entities. See the [Particles guide](../guides/particles.md).

## ParticleWorld

```cpp
using ParticleSystemHandle = uint32_t;   // 0 = failed
```

| Function | |
| --- | --- |
| `ParticleSystemHandle Spawn(path, position, rotation = {}, autoDestroy = true, scale = {1,1,1})` | loads (cached) and starts a `.kfx`. `autoDestroy` removes it once it completes. Rotation in radians. |
| `ParticleSystemHandle SpawnFromData(const ParticleSystemData& data, position, outErrors = nullptr)` | from data in memory. Never auto-destroyed. |
| `ParticleSystemInstance* Find(handle)` | null once it's gone |
| `void Destroy(handle)` | removes it and its particles now |
| `const ParticleSystemData* LoadSystem(path)` | load without spawning |
| `size_t GetSystemCount() const` | |
| `uint32_t GetParticleCount() const` | live particles across all systems |
| `void Clear()` | destroys everything and drops the cache. Done on map load. |

## ParticleSystemInstance

```cpp
#include "particle_sim.h"
```

| Function | |
| --- | --- |
| `void SetTransform(position, rotation, scale = {1,1,1}, bool teleport = false)` | `teleport` skips trails and inherited velocity for the jump |
| `const Vector3& GetPosition() const` | |
| `void Activate(bool reset = true)` | start spawning |
| `void Deactivate()` | stop spawning; live particles finish |
| `void Clear()` | remove every particle |
| `bool IsActive() const` | |
| `bool IsComplete() const` | inactive or done spawning, and no particle left |
| `bool SetUserFloat(name, value)`, `float GetUserFloat(name) const` | user parameters |
| `void SetTimeScale(float)` | |
| `uint32_t GetParticleCount() const` | |
| `bool GetBounds(Vector3& outMin, Vector3& outMax) const` | world-space box; false when empty |
| `size_t GetEmitterCount() const` | |

`ParticleSystemEntity::GetInstance()` gives the instance of a map-placed system.
