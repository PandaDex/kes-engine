---
title: MapScript
description: IMapScriptable, ports, calls, links and the MapScriptSystem.
sidebar:
  order: 6
---

```cpp
#include "map_script.h"
```

See the [MapScript guide](../guides/mapscript.md) for how links work.

## IMapScriptable

Implement next to `Entity` to take part in MapScript.

```cpp
class IMapScriptable
{
public:
    virtual const MapScriptPorts& GetMapScriptPorts() const = 0;
    virtual bool AcceptInput(const std::string& input, const MapScriptCall& call) = 0;
};
```

`AcceptInput` returns false for inputs it doesn't handle; those are logged. Every scriptable entity also takes `Kill`, handled by the engine.

## Types

```cpp
struct MapScriptPort
{
    std::string name;
    std::string type = "void";   // void, string, float, integer, bool
};

struct MapScriptPorts
{
    std::vector<MapScriptPort> inputs;
    std::vector<MapScriptPort> outputs;
    bool HasInput(std::string_view name) const;
    bool HasOutput(std::string_view name) const;
};

struct MapScriptCall
{
    Entity* caller = nullptr;      // whose output fired; may be null
    Entity* activator = nullptr;   // who started the chain; may be null
    std::string value;             // link parameter, or the output's value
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
| `void FireOutput(Entity& source, std::string_view output, Entity* activator = nullptr, std::string_view value = {})` | queues the output's links. `Entity::FireOutput` calls this. |
| `bool SendInput(Entity& target, const std::string& input, Entity* caller = nullptr, Entity* activator = nullptr, const std::string& value = {})` | delivers an input now, without a link. False when the target isn't scriptable or rejects it. |
| `size_t GetPendingEventCount() const` | queued deliveries |
| `double GetTime() const` | MapScript clock, seconds |
| `void Clear()` | removes every link and pending event. Done on map load. |

Queued events are delivered in `Update`, after entity updates, in firing order once their delay has passed. Inputs fired during delivery wait for the next `Update`.
