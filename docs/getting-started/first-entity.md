---
title: Your first entity
description: Write a component and a system, expose them to the editor, place the entity in a map and run it.
sidebar:
  order: 3
---

This walks through a small entity: a model that spins, with a speed set in the editor, an input that reverses it and an output fired on every full turn. It assumes the example game in `game/` builds and runs.

## 1. Write the component

An entity is a set of components. The spinner reuses the engine's `Model` component for the model, material and scale keys, and adds its own:

```cpp
// game/src/spinner.h
#pragma once
#include "ecs_reflection.h"
#include "ecs_scheduler.h"

// Spins the entity around its vertical axis.
struct SpinnerComponent
{
    K_COMPONENT(Spinner)

    // Degrees per second.
    K_PROPERTY()
    float speed = 90.0f;

    K_INPUT(Reverse, Help="Spin the other way.")
    K_OUTPUT(OnFullTurn, Help="Fired after every full turn.")

    float turned = 0.0f;

    void InputReverse(const EntityInput&) { speed = -speed; }
};

// Model that spins around its vertical axis.
K_ENTITY(Point, Name="SpinnerEntity", Bases="Targetname, Angles", Color="255 200 0", Size="-16 -16 -16, 16 16 16",
    Components="Model, Spinner")

void RunSpinners(EcsWorld& ecs, const SystemContext& context);
```

```cpp
// game/src/spinner.cpp
#include "spinner.h"
#include <cmath>
#include "entity_world.h"
#include "game_context.h"

void RunSpinners(EcsWorld& ecs, const SystemContext& context)
{
    for (auto [entity, transform, spinner] : ecs.Query<TransformComponent, SpinnerComponent>())
    {
        const float step = spinner.speed * context.dt;
        transform.rotation.y += step * 3.14159265f / 180.0f;

        spinner.turned += std::fabs(step);
        if (spinner.turned >= 360.0f)
        {
            spinner.turned -= 360.0f;
            context.game->entities->FireOutput(entity, "OnFullTurn");
        }
    }
}
```

A few things to notice:

- The component is plain data plus an input handler. The behaviour is in the system, which runs once per frame over every entity with a transform and a spinner.
- `rotation` is in radians: x pitch, y yaw, z roll.
- The markup is read by `dec-gen`, which generates the code that parses **Speed** from the map and routes **Reverse** to `InputReverse`. The input handler is named `Input` + the input's name.

Add both files to `GAME_SOURCES` in `game/CMakeLists.txt`.

## 2. Add the system

The class registers itself; the system is added before `EngineStart`:

```cpp
#include "spinner.h"

EngineApp app = {};
EngineAddSystem(app, { "Spinners", SystemPhase::Update, RunSpinners });
if (!EngineStart(app))
    return 1;
```

`Update` runs every frame before models are animated, so the model is drawn at the new angle the same frame.

## 3. Generate the editor definition

The editor learns about entity classes from `.dec` files. Generate the game's from its headers:

```sh
cmake --build out/build/dev --target game_dec
```

This writes `game/editor/kes.dec` (the file is named after the project). The class shows up in the editor with the keys of the `Model` component (Model, Material, Scale and the rest), a **Speed** key with a default of 90, a **Reverse** input and an **OnFullTurn** output. Run the target again whenever you change the markup.

## 4. Place it

1. Start the KES Editor and open `game/kes.kproject` (**File > Open Project**).
2. Open `content/maps/startup.map`.
3. Pick **SpinnerEntity** from the entity tool and click in a 2D view to place it.
4. In Properties, set **Model** to a `.mdl` from `meshes/`.
5. Save, then press **F9** to compile `startup.mapc`.

To try the output, place a `LightEntity` and add a link on the spinner's **Outputs** tab: `OnFullTurn` > the light > `Toggle`. The light now flips on every turn.

## 5. Run

Build and run the `game` target. The spinner turns at the speed set in the map.

## Next steps

- [Entities](../guides/entities.md) covers components, systems, hooks, spawning from code, tags and the full markup syntax.
- [MapScript](../guides/mapscript.md) covers outputs, inputs, delays and parameters.
- [GameContext](../api/game-context.md) is how an entity reaches audio, physics, the scene and other entities.
