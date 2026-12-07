---
title: MapScript
description: Connect entity outputs to inputs in the editor, and handle them in C++.
sidebar:
  order: 2
---

MapScript is the editor's output → input wiring, the same idea as Hammer's I/O system. A trigger's `OnStartTouch` can open a door, a relay can fan one event out to several entities, and a link can wait a few seconds before it fires. There is no scripting language: the logic lives in the entities.

## Links

A link is set up on the **Outputs** tab of an entity's properties in the editor:

| Field | Meaning |
| --- | --- |
| Output | the output of this entity, e.g. `OnStartTouch` |
| Target | the entity that receives it |
| Input | the target's input, e.g. `Open` |
| Parameter | passed to the input. Empty passes the output's own value through. |
| Delay | seconds before delivery |
| Once | the link is removed after it fires |

Links point at the target's GUID, which every entity gets when it's placed. Renaming entities doesn't break links.

## Making an entity scriptable

Implement `IMapScriptable` next to `Entity`:

```cpp
class DoorEntity : public Entity, public IMapScriptable
{
    K_INPUT(Open)
    K_INPUT(Close)
    K_OUTPUT(OnOpened)

public:
    const MapScriptPorts& GetMapScriptPorts() const override
    {
        static const MapScriptPorts ports = {
            { { "Open" }, { "Close" } },   // inputs
            { { "OnOpened" } },            // outputs
        };
        return ports;
    }

    bool AcceptInput(const std::string& input, const MapScriptCall& call) override
    {
        if (input == "Open")
        {
            Open();
            FireOutput("OnOpened", call.activator);
            return true;
        }
        if (input == "Close")
        {
            Close();
            return true;
        }
        return false;   // logged as unhandled
    }
};
```

List the same ports with `K_INPUT` / `K_OUTPUT` and regenerate the `.dec` (see [Editor definitions](entities.md#editor-definitions)) so they appear in the editor.

Every scriptable entity also accepts `Kill`, which destroys it.

## What an input receives

```cpp
struct MapScriptCall
{
    Entity* caller;      // the entity whose output fired
    Entity* activator;   // the entity that started the chain, e.g. the player in a trigger
    std::string value;   // the link's parameter, or the output's value when that is empty
};
```

`caller` and `activator` can be null if they were destroyed before a delayed link arrived.

Typed inputs (`K_INPUT(SetIntensity, float)`) get their value as a string. Parse it with `entityprops::ParseFloat(call.value, fallback)`.

## Delivery order

`FireOutput` never calls the target directly. It queues every link of that output, and `World::Update` delivers them after the entity updates, once their delay has passed. An input fired while the queue is being delivered waits until the next update, so a loop of links can't hang a frame.

Links on entities that don't implement `IMapScriptable`, and links to ports that don't exist, are logged when the map loads.

## From code

```cpp
MapScriptSystem& script = *game->mapScript;

// Send an input straight away, without a link
script.SendInput(*door, "Open", /*caller*/ this, /*activator*/ player);

// Add a link at runtime
MapScriptLink link;
link.output = "OnTrigger";
link.target = door->GetGuid();
link.input = "Open";
link.delay = 1.5f;
script.AddLink(relay->GetGuid(), link);
```

Entities created from code get a random GUID. Use `EntityManager::SetEntityGuid` if a link needs to find them by a known one.

## Built-in ports

| Class | Inputs | Outputs |
| --- | --- | --- |
| `TriggerEntity` | Enable, Disable, Toggle | OnStartTouch, OnEndTouch |
| `BrushEntity` | Enable, Disable, Toggle, Show, Hide, EnableCollision, DisableCollision | |
| `LightEntity` | TurnOn, TurnOff, Toggle, SetIntensity (float) | |
| `AudioSourceEntity` | Play, Stop, Toggle | |
| `CameraEntity` | Activate, Deactivate | |
| `FogVolumeEntity` | Enable, Disable, Toggle | |
| `PostProcessVolumeEntity` | Enable, Disable, Toggle, SetWeight (float) | |
| `DecalEntity` | Enable, Disable, Toggle, SetOpacity (float) | |
| `ParticleSystemEntity` | Activate, Deactivate, Toggle, Restart, Kill, SetUserParameter (string) | OnFinished |
| `LogicRelayEntity` | Trigger, Enable, Disable, Toggle | OnTrigger |
| `LogicAutoEntity` | | OnMapSpawn |

`LogicAutoEntity` fires `OnMapSpawn` once after every map entity has started. Use it for things that should happen when a level begins.
