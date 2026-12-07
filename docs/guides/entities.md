---
title: Entities
description: Entity lifecycle, map properties, spawning from code, the player class and editor definitions.
sidebar:
  order: 1
---

Gameplay objects are C++ classes derived from `Entity`. KES uses plain inheritance, not an ECS: an entity owns its data and overrides the hooks it needs.

```cpp
class Entity
{
public:
    Vector3 Position;              // meters
    Vector3 Rotation;              // radians: x pitch, y yaw, z roll
    std::vector<std::string> Tags;

    virtual void Start();
    virtual void Update(float dt);
    virtual void FixedUpdate(float fixedDt);
    virtual void Teleport(const Vector3& newPosition);
    virtual bool ApplyProperty(const std::string& name, const std::string& value);
    virtual void ApplyMapGeometry(const MapEntityGeometry& geometry);

    void Destroy();

protected:
    virtual void OnDestroy();
    void FireOutput(std::string_view output, Entity* activator = nullptr, std::string_view value = {});

    GameContext* game;
};
```

The engine's coordinate system is left-handed and Y-up. One unit is one meter.

## Lifecycle

| Step | When |
| --- | --- |
| constructor | `EntityManager::CreateEntity`, during map load or from code |
| `ApplyProperty` | once per map key, map entities only |
| `ApplyMapGeometry` | solid (brush) entities only, before `Start` |
| `Start` | before the entity's first update. Map entities all start after the whole map has been created, so `Start` can look up other entities. |
| `FixedUpdate` | every fixed step, 50 Hz by default. Physics movement goes here. |
| `Update` | every frame, after the fixed steps |
| `OnDestroy` | once, after `Destroy()` was called, at the end of the frame |

`World::Update` runs entity updates, then MapScript deliveries, then particles. While the world is paused (`EngineSetPaused`) neither `Update` nor `FixedUpdate` run.

`Destroy()` only marks the entity. It disappears from queries at once and is deleted at the end of the frame, so a pointer obtained in the same frame stays valid until then.

## Reaching the rest of the engine

`game` points to the world's [GameContext](../api/game-context.md): the scene, assets, audio, collision, particles, input, the main camera and the other entities.

```cpp
void DoorEntity::Start()
{
    game->Play3DSound("sounds/door_open.snd", Position, 0.5f);
    if (auto* player = game->GetEntityOfClassWithTag<EnginePlayerEntity>(kPlayerTag))
        GameLogf("Player is %.1f m away", Vector3Length(player->Position - Position));
}
```

## Map properties

The editor stores entity keys as strings. Each one is passed to `ApplyProperty(name, value)`. Return `true` for keys you handled and pass the rest to the base class.

```cpp
bool LampEntity::ApplyProperty(const std::string& name, const std::string& value)
{
    if (name == "Brightness")
    {
        brightness = entityprops::ParseFloat(value, brightness);
        return true;
    }
    return Entity::ApplyProperty(name, value);
}
```

`entity_property_utils.h` has the parsers: `ParseFloat`, `ParseBool`, `ParseVector3`, `ParseString`, `SplitList`, `Unquote`, each with a fallback value.

Some keys are handled for every entity:

| Key | Effect |
| --- | --- |
| origin, angles | become `Position` and `Rotation` before `ApplyProperty` is called |
| name | added to `Tags`, so `HasTag("door_1")` finds it |
| `Tags` | a list separated by commas or spaces, added to `Tags` |
| `UseGravity` | drops the entity onto whatever is below it. No rigid body, just a fall. |

Solid entities also get `Size`, the size of their bounds.

## Spawning from code

```cpp
auto* light = game->entities->CreateEntity<LightEntity>(LightType::Point);
light->SetColor(1.0f, 0.5f, 0.2f);
light->SetRange(6.0f);
light->Teleport({ 0.0f, 2.0f, 0.0f });
```

`CreateEntity<T>(args...)` forwards its arguments to the constructor and gives the entity an id and a random GUID. It starts on the next update. Entities created from code don't need to be registered.

## Finding entities

| Call | Returns |
| --- | --- |
| `game->GetEntityOfClass<T>()` | first live entity of type `T` (or derived) |
| `game->GetEntityOfClassWithTag<T>(tag)` | the same, with a tag |
| `game->entities->GetEntityById(id)` | by runtime id |
| `game->entities->GetEntityByGuid(guid)` | by the GUID the editor gave it |
| `game->entities->ForEachActive(fn)` | every live entity |

The lookups walk the entity list with `dynamic_cast`. Cache the result rather than calling them every frame.

## Registering classes

Maps refer to classes by name. Register game classes before `EngineStart`:

```cpp
EngineRegisterEntityClass<DoorEntity>(app, "DoorEntity");

// With a custom factory:
EngineRegisterEntityClass(app, "Crate", [](EntityManager& manager, GameContext&) -> Entity* {
    return manager.CreateEntity<CrateEntity>(CrateEntity::Kind::Wood);
});
```

A map entity whose class isn't registered is skipped with a warning.

## The player

When a map loads, the world spawns the player class at the first `PlayerStartEntity`. The default is `EnginePlayerEntity`, a first-person controller with a capsule collider:

- **Walking** (default): gravity, jumping, sprinting, steps up to 0.4 m, slopes up to about 45 degrees. Jumps are buffered briefly and still allowed for a moment after walking off a ledge. Falling 200 m below the spawn point puts the player back on it.
- **Flying**: free flight that slides along walls.
- **Noclip**: free flight through everything.

In debug builds F3 cycles the modes. The input actions it reads are listed in [Input](input.md#actions-the-default-player-uses).

Replace it with your own class, or derive from it:

```cpp
class MyPlayer : public EnginePlayerEntity
{
public:
    using EnginePlayerEntity::EnginePlayerEntity;   // takes InputState&
    void Update(float dt) override
    {
        EnginePlayerEntity::Update(dt);
        if (InputActionPressed(input, "InputAction_Interact"))
            Interact();
    }
};

EngineRegisterPlayerClass<MyPlayer>(app, "MyPlayer");
```

`EngineRegisterPlayerClass<T>` constructs `T` from `(Camera&, InputState&)`, `(InputState&)` or `()`, whichever it has. The player entity is tagged `Player` (`kPlayerTag`), which triggers react to by default.

Tuning: `SetMoveSpeed`, `SetSprintSpeed`, `SetFlySpeed`, `SetJumpHeight`, `SetGravity`, `SetMouseLookScale`, `SetStickLookSpeed`. Subclasses can also change the protected fields (`stepHeight`, `eyeOffset`, `colliderRadius`, ...) and reuse `StepWalking`, `UpdateFlying`, `MoveWithCollision` and `UpdateLook`. See [EnginePlayerEntity](../api/built-in-entities.md#engineplayerentity).

## Editor definitions

The editor reads entity classes, keys, inputs and outputs from `.dec` files. You don't write them by hand. Mark up the header and run `dec-gen`:

```cpp
#include "entity.h"   // brings in reflection.h

// Something the player can use.
K_BASE(Name="Interactable")
class InteractableEntity : public SkinnedModelEntity
{
    K_KEY(Prompt, string, Label="Prompt", Help="Text after the key hint.")
};

K_ENUM()
enum class Need { Hunger, Sleep, K_VALUE(Label="Hygiene (shower)") Hygiene };

// Refills one need.
K_ENTITY(Point, Bases="Targetname, Angles", Color="120 200 255", Size="-16 -16 0, 16 16 32", Group="MyGame/Needs")
class NeedStationEntity : public InteractableEntity
{
    K_PROPERTY(Label="Need")
    Need need = Need::Hunger;

    // How much one use restores (0-100).
    K_PROPERTY()
    float amount = 25.0f;

    K_INPUT(Refill, Help="Fill it up again.")
    K_OUTPUT(OnUsed, Help="A player finished using it. Activator = the player.")
};
```

The macros expand to nothing. They only exist for `dec-gen`.

| Macro | Meaning |
| --- | --- |
| `K_ENTITY(Point \| Solid, ...)` | an entity class. `Name` (default: the C++ name), `Description`, `Group` (`/` nests), `Bases` (shared key sets from `base.dec`: `Targetname`, `Angles`, `EnableDisable`, `Kill`, `RigidBody`, `Occlusion`), `Color`, `Size`, `Exclude`. |
| `K_BASE(Name=...)` | a base class whose keys several entities share |
| `K_PROPERTY(...)` | before a member. The key is the member name capitalized (`range`, `m_range` → `Range`). The type comes from the C++ type, the default from the initializer. Override with `Key=`, `Type=`, `Label=`, `Default=`, `Help=`, `Choices=`. |
| `K_KEY(Key, Type, ...)` | a key that isn't a single member |
| `K_INPUT(Name, Type)`, `K_OUTPUT(Name, Type)` | MapScript ports. Type is optional: `string`, `float`, `integer`, `bool`. |
| `K_ENUM()`, `K_VALUE(Label=...)` | an enum used as a choices key |

Key types: `float`, `integer`, `boolean`, `string`, `vector`, `choices`, and asset pickers such as `studio` (model), `material`, `sound`, `animation`, `animgraph`, `particlesystem`, `environment`.

A `//` comment directly above a macro becomes its description or help text. One C++ class registered under two names takes two `K_ENTITY` lines; `Exclude="Key, Port"` drops keys from one of them.

Generate the files:

```sh
cmake --build <build> --target game_dec     # your game → <project>/editor/<name>.dec
cmake --build <build> --target engine_dec   # engine classes → tools/kes-editor/entities/kes.dec
```

C++ base classes are followed into engine headers, so a class derived from `SkinnedModelEntity` inherits its keys in the editor. Files are only rewritten when they change. `dec-gen` reports markup mistakes with file and line and writes nothing.

The markup doesn't parse keys at runtime. `ApplyProperty` still has to handle every key the markup declares.

## Built-in classes

The engine ships lights, triggers, brushes, models, cameras, sound sources, fog and post-process volumes, decals, particle systems, a sky and logic helpers. Their keys and ports are listed in [Built-in entities](../reference/entities.md).
