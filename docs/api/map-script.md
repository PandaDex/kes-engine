---
title: MapScript
description: Ports on components, input calls, links and the MapScriptSystem.
sidebar:
  order: 6
---

```cpp
#include "map_script.h"
```

See the [MapScript guide](../guides/mapscript.md) for how links work.

## Ports

Components declare ports with `K_INPUT(Name)` and `K_OUTPUT(Name)` and handle an input in a member function named `Input` + the input's name:

```cpp
struct DoorComponent
{
    K_COMPONENT(Door)
    K_INPUT(Open)
    K_OUTPUT(OnOpened)
    void InputOpen(const EntityInput& input);
};
```

An input goes to every component of the entity that declares it. Every entity also takes `Kill`, handled by the engine. `EntityClassRegistry::HasInput` and `HasOutput` tell whether an entity has a port.

## Types

```cpp
struct EntityInput
{
    EcsWorld& world;
    GameContext* game;
    EntityHandle self;
    EntityHandle caller;      // whose output fired; may be invalid
    EntityHandle activator;   // who started the chain; may be invalid
    std::string_view value;   // link parameter, or the output's value
};

struct MapScriptLink
{
    std::string output;
    Guid target;
    std::string input;
    std::string parameter;   // "" = pass the output's value through
    float delay = 0.0f;      // seconds
    bool once = false;       // removed after it fires
};
```

## MapScriptSystem

Owns the current map's links and delivers inputs. Reached through `game->mapScript` or `World::GetMapScript()`.

| Function | |
| --- | --- |
| `void AddLink(const Guid& source, MapScriptLink link)` | adds a link from an entity's output |
| `const std::vector<MapScriptLink>* GetLinks(const Guid& source) const` | null when the entity has none |
| `size_t GetLinkCount() const` | |
| `void FireOutput(EntityHandle source, std::string_view output, EntityHandle activator = {}, std::string_view value = {})` | queues the output's links. `EntityWorld::FireOutput` calls this. |
| `bool SendInput(EntityHandle target, std::string_view input, EntityHandle caller = {}, EntityHandle activator = {}, std::string_view value = {})` | delivers an input now, without a link. False when the entity is gone or none of its components takes the input. |
| `size_t GetPendingEventCount() const` | queued deliveries |
| `double GetTime() const` | MapScript clock, seconds |
| `void Clear()` | removes every link and pending event. Done on map load. |

Queued events are delivered in `Update`, after the `Update` and `Animation` phases, in firing order once their delay has passed. Inputs fired during delivery wait for the next `Update`.
