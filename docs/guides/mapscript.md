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

## Ports on components

Inputs and outputs are declared on components with `K_INPUT` / `K_OUTPUT`. An input is handled by a member function named `Input` + the input's name:

```cpp
struct DoorComponent
{
    K_COMPONENT(Door)
    K_INPUT(Open)
    K_INPUT(Close)
    K_OUTPUT(OnOpened)

    bool open = false;

    void InputOpen(const EntityInput& input)
    {
        open = true;
        input.game->entities->FireOutput(input.self, "OnOpened", input.activator);
    }
    void InputClose(const EntityInput&) { open = false; }
};
```

The generated code routes each input to the components that declare it; regenerate the `.dec` (see [Editor definitions](entities.md#editor-definitions)) so the ports appear in the editor.

Every entity also accepts `Kill`, which destroys it.

## What an input receives

```cpp
struct EntityInput
{
    EcsWorld& world;
    GameContext* game;
    EntityHandle self;
    EntityHandle caller;      // the entity whose output fired
    EntityHandle activator;   // the entity that started the chain, e.g. the player in a trigger
    std::string_view value;   // the link's parameter, or the output's value when that is empty
};
```

`caller` and `activator` are invalid if they were destroyed before a delayed link arrived.

Typed inputs (`K_INPUT(SetIntensity, float)`) get their value as a string. Parse it with `textparse::ParseFloat(std::string(input.value), fallback)`.

## Delivery order

`FireOutput` never calls the target directly. It queues every link of that output, and `World::Update` delivers them after the `Update` and `Animation` phases, once their delay has passed. An input fired while the queue is being delivered waits until the next update, so a loop of links can't hang a frame.

Links to entities or ports that don't exist are logged when the map loads.

## From code

```cpp
MapScriptSystem& script = *game->mapScript;

// Send an input straight away, without a link
script.SendInput(door, "Open", /*caller*/ self, /*activator*/ player);

// Add a link at runtime
MapScriptLink link;
link.output = "OnTrigger";
link.target = game->entities->GetGuid(door);
link.input = "Open";
link.delay = 1.5f;
script.AddLink(game->entities->GetGuid(relay), link);
```

Entities created from code get a random GUID. Use `EntityWorld::SetGuid` if a link needs to find them by a known one.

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
| `ParticleSystemEntity` | Activate, Deactivate, Toggle, Restart, ClearParticles, SetUserParameter (string) | OnFinished |
| `LogicRelayEntity` | Trigger, Enable, Disable, Toggle | OnTrigger |
| `LogicAutoEntity` | | OnMapSpawn |

`LogicAutoEntity` fires `OnMapSpawn` once after every map entity has started. Use it for things that should happen when a level begins.
