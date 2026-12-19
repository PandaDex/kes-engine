---
title: Entities
description: Components, systems, entity classes, map keys, spawning from code, the player and editor definitions.
sidebar:
  order: 1
---

Gameplay objects are entities made of components. An entity is only a handle; its data lives in components, plain structs stored together per type. Systems are functions that run over every entity with a given set of components, in a fixed order each step and frame.

```cpp
struct SpinComponent
{
    K_COMPONENT(Spin)
    K_PROPERTY()
    float speed = 1.0f; // radians per second
};

EngineAddSystem(app, { "Spin", SystemPhase::Update, [](EcsWorld& ecs, const SystemContext& context)
    {
        for (auto [entity, transform, spin] : ecs.Query<TransformComponent, const SpinComponent>())
            transform.rotation.y += spin.speed * context.dt;
    } });
```

The engine's coordinate system is left-handed and Y-up. One unit is one meter.

## Entities and handles

An `EntityHandle` is an index plus a generation. A handle to a destroyed entity never refers to an entity that reuses its slot, so handles are safe to keep. `IsValid()` only tells an empty handle apart; check them with `IsAlive`, or just call `Get<T>`, which returns null for a dead entity.

Never keep a pointer to a component across frames. Components of one type are stored packed together, so adding or removing one can move the others. Keep the handle and call `Get<T>` again.

Every entity has two components:

| Component | |
| --- | --- |
| `TransformComponent` | `position` in meters, `rotation` in radians (x pitch, y yaw, z roll, applied X, then Y, then Z) |
| `EntityInfoComponent` | `className`, `guid`, `tags` (the map name first) |

Solid map entities also get `MapGeometryComponent`, their brush meshes and hulls.

## Systems and phases

Systems run in phases. Each fixed step (50 Hz by default) runs, in order:

| Phase | For |
| --- | --- |
| `Think` | decisions, timers |
| `Movement` | character movement (the player walks here) |
| `PrePhysics` | setting physics targets, gravity |
| physics step | |
| `PostPhysics` | reading physics results |
| `Touch` | overlap checks (triggers) |

Each frame then runs:

| Phase | For |
| --- | --- |
| `Update` | per-frame logic, the player's look and camera |
| `Animation` | models and animation graphs |
| MapScript | outputs fired so far are delivered |
| `Transforms` | poses read back from physics (dynamic brushes) |
| `RenderSync` | pushing state to the scene: lights, decals, fog, post process, sky, the camera |
| `AudioSync` | sound source positions |

Inside a phase, systems run in the order they were added unless `after` or `before` names say otherwise. Adding a system with the name of an engine system replaces it.

```cpp
EngineAddSystem(app, { "Lights", SystemPhase::RenderSync, MyLightSync });   // replaces the engine's
EngineAddSystem(app, { "Doors", SystemPhase::Touch, RunDoors, { "Triggers" } });   // after Triggers, same phase
```

`SystemContext` has `game` (the [GameContext](../api/game-context.md)), `dt` and `tick` (the fixed step count). While the world is paused (`EngineSetPaused`) no phase runs.

A system may destroy entities and add or remove components while it iterates. Destroyed entities and removed components vanish from queries at once and are freed at the end of the frame.

## Queries

```cpp
for (auto [entity, transform, light] : ecs.Query<const TransformComponent, LightComponent>())
    ...
for (auto [entity, info] : ecs.Query<const EntityInfoComponent>(With<PlayerComponent>{}, Without<GravityComponent>{}))
    ...
```

Each row is the handle and a reference to each listed component. `const` marks read-only access. `With<>` and `Without<>` filter by components without reading them.

## Lifecycle hooks

A component may have any of these member functions. Generated code finds them; nothing has to be registered by hand.

| Hook | When |
| --- | --- |
| `bool ApplyKey(std::string_view key, const std::string& value)` | once per map key it declares, before `OnSpawn` |
| `bool ApplyOtherKey(std::string_view key, const std::string& value)` | keys with a variable name, such as `User.<name>` |
| `void OnSpawn(const EntityContext&)` | once, before the entity's first update. Map entities all spawn after the whole map has been created, so `OnSpawn` can look up other entities. |
| `void OnTeleport(const EntityContext&)` | after `EntityWorld::Teleport` moved the entity |
| `void OnKeysChanged(const EntityContext&)` | after `EntityWorld::ApplyKey` changed a key of a started entity, on every component of it. For what `OnSpawn` built from keys. |
| `void OnDestroy(const EntityContext&)` | once, when the entity or the component is freed |
| `void Input<Name>(const EntityInput&)` | a MapScript input, see below |

`EntityContext` has `world` (the `EcsWorld`), `game` and `self`, plus `Get<T>()` for the entity's other components.

## Entity classes

Maps refer to classes by name. A class is a list of components plus default keys, declared with `K_ENTITY`:

```cpp
K_ENTITY(Point, Name="SpinnerEntity", Bases="Targetname, Angles", Components="Model, Spin",
    Defaults={ "Speed" : "2" })
```

Classes in engine and game headers register themselves when the program starts. Classes made in code can be added with `EngineRegisterEntityClass(app, EntityClass{ "Crate", false, { "Model", "Crate" }, {} })`.

A map entity whose class isn't registered is skipped with a warning.

## Map keys

The editor stores keys as strings. When an entity spawns, defaults are applied first, then the map's keys. Each key goes to the components that declare it: generated code parses `K_PROPERTY` members by type, and other keys go to the component's `ApplyKey`.

Some keys are handled for every entity:

| Key | Effect |
| --- | --- |
| origin, angles | become the transform |
| name | the first tag, so `FindByTag("door_1")` finds it |
| `Tags` | a list separated by commas or spaces, added to the tags; a class default is used when the map sets none |
| `UseGravity` | adds `GravityComponent`: the entity drops onto whatever is below it. No rigid body, just a fall. |

Solid entities also get `Size`, the size of their bounds.

To change keys on a live entity, use `game->entities->ApplyKey(entity, "Size", "4 2 4")` or `ApplyKeys(entity, keys)`. Components that build things from keys in `OnSpawn` (scene objects, colliders, water) rebuild them in `OnKeysChanged`.

## Spawning from code

```cpp
EntitySpawnDesc desc;
desc.className = "LightEntity";
desc.position = { 0.0f, 2.0f, 0.0f };
desc.keys = { { "Color", "1 0.5 0.2" }, { "Range", "6" } };
const EntityHandle light = game->entities->Spawn(desc);
```

The entity gets a random GUID and spawns (`OnSpawn`) before the next step. Until then systems skip it, but `Get`, `FindByTag` and the other lookups find it. For entities that are not a class, `Create(position, rotation, name)` makes one with only a transform and info, and components are added with `GetEcs().Add(entity, component)`.

`Destroy(entity)` hides it from queries at once and frees it at the end of the frame.

## Finding entities

| Call on `EntityWorld` | Returns |
| --- | --- |
| `FindFirst<T>()` | first entity with component `T` |
| `FindFirstWithTag<T>(tag)` | the same, with a tag |
| `FindByTag(tag)` | first entity with a tag |
| `FindByGuid(guid)` | by the GUID the editor gave it |
| `FindColliderOwner(collider)` | the entity a physics collider belongs to |
| `Get<T>(entity)` | a component, or null |
| `GetPosition(entity)`, `GetRotation(entity)` | its transform |

`FindByGuid` and `FindColliderOwner` are hash lookups; the others walk a component list, so cache the handle rather than calling them every frame.

## MapScript ports

Inputs and outputs are declared on components:

```cpp
struct DoorComponent
{
    K_COMPONENT(Door)
    K_INPUT(Open, Help="Open the door.")
    K_OUTPUT(OnOpened)

    void InputOpen(const EntityInput& input)
    {
        open = true;
        input.game->entities->FireOutput(input.self, "OnOpened", input.activator);
    }
    bool open = false;
};
```

An input goes to every component of the entity that declares it. Every entity also takes `Kill`. See [MapScript](mapscript.md).

## The player

When a map loads, the world spawns the player class at the first `PlayerStartEntity` and tags it `Player` (`kPlayerTag`), which triggers react to by default. The default class is `EnginePlayerEntity`, an entity with `PlayerComponent`, a first-person controller with a capsule collider:

- **Walking** (default): gravity, jumping, sprinting, steps up to 0.4 m, slopes up to about 45 degrees. Jumps are buffered briefly and still allowed for a moment after walking off a ledge. Falling 200 m below the spawn point puts the player back on it.
- **Flying**: free flight that slides along walls.
- **Noclip**: free flight through everything.

In debug builds F3 cycles the modes. The input actions it reads are listed in [Input](input.md#actions-the-default-player-uses).

Its tuning fields are public: `moveSpeed`, `sprintSpeed`, `flySpeed`, `jumpHeight`, `gravity`, `stepHeight`, `eyeOffset`, `colliderRadius`, `mouseLookScale`, `stickLookSpeed` and the rest.

To add behaviour, give your own player class `Player` plus your components, and select it:

```cpp
K_ENTITY(Point, Name="MyPlayer", Components="Player, Interactor")

EngineSetPlayerClass(app, "MyPlayer");
```

To replace the movement, leave `Player` out, or replace the `PlayerMovement`, `PlayerCollider` and `Player` systems.

## Editor definitions

The editor reads entity classes, keys, inputs and outputs from `.dec` files. You don't write them by hand. Mark up the header; `dec-gen` writes the `.dec` and the C++ that registers the components and classes.

```cpp
#include "ecs_reflection.h"

K_ENUM()
enum class Need { Hunger, Sleep, K_VALUE(Label="Hygiene (shower)") Hygiene };

struct NeedStationComponent
{
    K_COMPONENT(NeedStation)

    K_PROPERTY(Label="Need")
    Need need = Need::Hunger;

    // How much one use restores (0-100).
    K_PROPERTY(Min=0, Max=100)
    float amount = 25.0f;

    K_INPUT(Refill, Help="Fill it up again.")
    K_OUTPUT(OnUsed, Help="A player finished using it. Activator = the player.")

    void InputRefill(const EntityInput& input);
};

// Refills one need.
K_ENTITY(Point, Name="NeedStationEntity", Bases="Targetname, Angles", Color="120 200 255", Size="-16 -16 0, 16 16 32",
    Group="MyGame/Needs", Components="Model, NeedStation")
```

The macros expand to nothing except `K_COMPONENT`, which gives the struct its name and id.

| Macro | Meaning |
| --- | --- |
| `K_COMPONENT(Name)` | first line of a component struct |
| `K_ENTITY(Point \| Solid, ...)` | an entity class. `Name`, `Components` (in order), `Defaults`, `Description`, `Group` (`/` nests), `Bases` (shared key sets from `base.dec`: `Targetname`, `Angles`, `EnableDisable`, `Kill`, `RigidBody`, `Occlusion`), `Color`, `Size`, `Exclude`. |
| `K_PROPERTY(...)` | before a member. The key is the member name capitalized (`range`, `m_range` → `Range`). The type comes from the C++ type, the default from the initializer. Override with `Key=`, `Type=`, `Label=`, `Default=`, `Help=`, `Choices=`; `Min=`/`Max=` clamp numbers; `Aliases=` accepts older key names. |
| `K_KEY(Key, Type, ...)` | a key handled in `ApplyKey`. `Hidden=1` keeps it out of the `.dec` (for keys `base.dec` already has). |
| `K_INPUT(Name, Type)`, `K_OUTPUT(Name, Type)` | MapScript ports. Type is optional: `string`, `float`, `integer`, `bool`. |
| `K_ENUM()`, `K_VALUE(Label=...)` | an enum used as a choices key |

Key types: `float`, `integer`, `boolean`, `string`, `vector`, `choices`, and asset pickers such as `studio` (model), `material`, `sound`, `animation`, `animgraph`, `particlesystem`, `environment`.

A `//` comment directly above a macro becomes its description or help text. A class lists the keys and ports of all its components; two classes can share components, and `Exclude="Key, Port"` drops keys from one of them.

The engine and game builds run `dec-gen` for their sources. To write the `.dec` files:

```sh
cmake --build <build> --target game_dec     # your game → <project>/editor/<name>.dec
cmake --build <build> --target engine_dec   # engine classes → tools/kes-editor/entities/kes.dec
```

Files are only rewritten when they change. `dec-gen` reports markup mistakes with file and line and writes nothing.

## Built-in classes

The engine ships lights, triggers, brushes, models, cameras, sound sources, fog, water and post-process volumes, decals, particle systems, a sky and logic helpers. Their keys and ports are listed in [Built-in entities](../reference/entities.md), their components in [Built-in entities](../api/built-in-entities.md).
