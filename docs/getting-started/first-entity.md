---
title: Your first entity
description: Write a C++ entity, expose it to the editor, place it in a map and run it.
sidebar:
  order: 3
---

This walks through a small entity: a model that spins, with a speed set in the editor, an input that reverses it and an output fired on every full turn. It assumes the example game in `game/` builds and runs.

## 1. Write the class

Derive from `SkinnedModelEntity` so the model, material and scale keys come for free.

```cpp
// game/src/spinner_entity.h
#pragma once
#include "ent_skinned_model.h"
#include "map_script.h"

// Model that spins around its vertical axis.
K_ENTITY(Point, Bases="Targetname, Angles", Color="255 200 0", Size="-16 -16 -16, 16 16 16")
class SpinnerEntity : public SkinnedModelEntity, public IMapScriptable
{
    // Degrees per second.
    K_PROPERTY()
    float speed = 90.0f;

    K_INPUT(Reverse, Help="Spin the other way.")
    K_OUTPUT(OnFullTurn, Help="Fired after every full turn.")

public:
    void Update(float dt) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

private:
    float turned = 0.0f;
};
```

```cpp
// game/src/spinner_entity.cpp
#include "spinner_entity.h"
#include <cmath>
#include "entity_property_utils.h"

void SpinnerEntity::Update(float dt)
{
    const float step = speed * dt;
    Rotation.y += step * 3.14159265f / 180.0f;

    turned += std::fabs(step);
    if (turned >= 360.0f)
    {
        turned -= 360.0f;
        FireOutput("OnFullTurn");
    }

    SkinnedModelEntity::Update(dt);
}

bool SpinnerEntity::ApplyProperty(const std::string& name, const std::string& value)
{
    if (name == "Speed")
    {
        speed = entityprops::ParseFloat(value, speed);
        return true;
    }
    return SkinnedModelEntity::ApplyProperty(name, value);
}

const MapScriptPorts& SpinnerEntity::GetMapScriptPorts() const
{
    static const MapScriptPorts ports = { { { "Reverse" } }, { { "OnFullTurn" } } };
    return ports;
}

bool SpinnerEntity::AcceptInput(const std::string& input, const MapScriptCall& call)
{
    (void)call;
    if (input == "Reverse")
    {
        speed = -speed;
        return true;
    }
    return false;
}
```

A few things to notice:

- `Rotation` is in radians: x pitch, y yaw, z roll.
- Map keys arrive as strings in `ApplyProperty`. The `K_PROPERTY` markup only describes the key to the editor, it doesn't parse anything. Pass keys you don't handle to the base class.
- The ports in `GetMapScriptPorts` must match the `K_INPUT` / `K_OUTPUT` lines.

Add both files to `GAME_SOURCES` in `game/CMakeLists.txt`.

## 2. Register it

Map files create entities by class name. Register the class before `EngineStart`:

```cpp
#include "spinner_entity.h"

EngineApp app = {};
EngineRegisterEntityClass<SpinnerEntity>(app, "SpinnerEntity");
if (!EngineStart(app))
    return 1;
```

The name must match the `K_ENTITY` name, which defaults to the C++ class name.

## 3. Generate the editor definition

The editor learns about entity classes from `.dec` files. Generate the game's from its headers:

```sh
cmake --build out/build/dev --target game_dec
```

This writes `game/editor/kes.dec` (the file is named after the project). The class shows up in the editor with the keys of `SkinnedModelEntity` (Model, Material, Scale and the rest), a **Speed** key with a default of 90, a **Reverse** input and an **OnFullTurn** output. Run the target again whenever you change the markup.

## 4. Place it

1. Start the KES Editor and open `game/kes.kproject` (**File > Open Project**).
2. Open `content/maps/startup.fmap`.
3. Pick **SpinnerEntity** from the entity tool and click in a 2D view to place it.
4. In Properties, set **Model** to a `.kmodel` from `meshes/`.
5. Save, then press **F9** to compile `startup.fmapc`.

To try the output, place a `LightEntity` and add a link on the spinner's **Outputs** tab: `OnFullTurn` > the light > `Toggle`. The light now flips on every turn.

## 5. Run

Build and run the `game` target. The spinner turns at the speed set in the map.

## Next steps

- [Entities](../guides/entities.md) covers the lifecycle, spawning from code, tags and the full markup syntax.
- [MapScript](../guides/mapscript.md) covers outputs, inputs, delays and parameters.
- [GameContext](../api/game-context.md) is how an entity reaches audio, physics, the scene and other entities.
