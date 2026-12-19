---
title: Particles
description: Particle systems (.kfx), modules, value graphs, particle lights, and spawning them from maps and code.
sidebar:
  order: 8
---

Particle systems are `.kfx` files, edited in the editor's Particle System tab and simulated on the CPU. The editor preview runs the same simulation code as the game.

## Structure

A system holds **emitters**. Each emitter has a stack of **modules** per stage, run top to bottom, and a list of **renderers**:

| Stage | Runs | Modules |
| --- | --- | --- |
| Emitter Update | once per frame | Spawn Rate, Spawn Burst, Spawn Per Unit |
| Particle Spawn | once per new particle | Initialize Particle, Shape Location, Add Velocity, Inherit Velocity, Initialize Rotation, Set Attribute |
| Particle Update | every particle, every frame | Gravity, Drag, Linear Force, Curl Noise, Vortex, Point Attraction, Limit Speed, Scale Color, Scale Sprite Size, Scale Mesh Size, Sub UV Animation, Collision, Kill Volume, Kill If, Set Attribute |
| Render | when drawing | Sprite, Ribbon, Mesh, Light |

After the update modules, particles move by their velocity. Collision and Kill Volume run after that move.

Emitter properties: name, local space (particles follow the system), max particles, duration (0 = endless), loop and loop count, delay, seed (0 = a new random sequence each activation) and custom attributes.

## Values

Every numeric parameter is a value with a mode:

| Mode | |
| --- | --- |
| Constant | a number, vector or colour. HDR colours are fine. |
| Random | between Min and Max, fixed per particle. *Uniform* uses one random number for all components, which keeps a size square. |
| Curve | Scale × curve(input) |
| Gradient | an RGBA gradient over the input |
| Graph | the output of a node graph |

Curve and gradient inputs: NormalizedAge (0 at birth, 1 at death), Age, Speed, Random, EmitterTime, NormalizedLoopTime.

Renderer values are evaluated per particle as well, so a light's radius can shrink with age and a sprite's emissive can flicker.

### Graphs

Set a value to **Graph** and the editor creates a node graph for it. The graph's Output node gives the value. Available nodes:

- **Inputs**: particle attributes (position, velocity, color, size, age, normalized age, lifetime, random, mass, id, speed), custom attributes, emitter (time, loop time, delta time, position), user parameters
- **Constants**: Float, Vector, Color
- **Math**: Add, Subtract, Multiply, Divide, Min, Max, Power, Lerp, Clamp, Saturate, Abs, Negate, One Minus, Sin, Cos, Frac, Floor, Sqrt, Step, Smoothstep, Remap, Sine Wave
- **Vector**: Length, Normalize, Dot, Cross, Distance, Make Vector, Make Color, Split
- **Random**: Random Range (per particle or per frame), Noise (smooth 3D)
- **Curves**: Curve, Gradient

Values are float4. Scalars widen to vectors and wider values are cut to what the parameter needs.

**Set Attribute** writes any attribute from a value or graph, and **Kill If** kills particles whose condition is above 0.5. With graphs they cover most custom behaviour without new code.

## Renderers

- **Sprite**: camera-facing quads, optionally stretched along velocity or facing a fixed axis. Uses a `.mat` for base colour and texture (without a texture a sprite is a soft disc). Blend modes Additive, Alpha and Premultiplied. Flipbooks through `SubImages` (columns rows) and the Sub UV Animation module. Optional back-to-front sorting, lighting and an emissive multiplier.
- **Ribbon**: a strip through the emitter's particles from newest to oldest, for trails. Width per particle, Stretch or Tile texturing.
- **Mesh**: a `.mdl` per particle, rotated by the particle or its velocity. Drawn like scene objects, shadows included.
- **Light**: turns particles into lights, see below.

Sprite and ribbon batches draw in `SortOrder` (higher on top), then alpha-blended before additive, then far to near.

## Particle lights

A Light renderer makes each particle, or a share of them, a shadowless point light. They share the clustered light list with the scene's point and spot lights (4096 a frame in total, scene lights first), so they light every material, custom shaders included.

| Parameter | |
| --- | --- |
| Radius, Intensity, Color | values, so they can follow curves or graphs |
| Use Particle Color | multiply by the particle's colour and alpha |
| Fraction | share of particles that emit light, picked by each particle's random number |
| MaxLights | per emitter |

Over MaxLights, the particles with the lowest random numbers keep their lights (the same ones every frame) and take over the energy of the dropped ones, so the total brightness doesn't flicker.

Game code can add lights to the same list for one frame:

```cpp
ScenePointLight flash = {};
flash.position[0] = p.x; flash.position[1] = p.y; flash.position[2] = p.z;
flash.radius = 6.0f;
flash.color[0] = 4.0f; flash.color[1] = 3.0f; flash.color[2] = 2.0f;
game->scene->SubmitPointLight(flash);   // cleared at the start of every World::Update
```

## In maps

Place a `ParticleSystemEntity`:

| Key | |
| --- | --- |
| `System` | the `.kfx` |
| `AutoActivate` | start with the map (default on) |
| `Scale` | uniform scale |
| `User.<name>` | initial value of a user parameter |

It follows the entity's position and rotation. Inputs: Activate (resume spawning), Deactivate (stop spawning, live particles finish), Toggle, Restart, ClearParticles (remove every particle; `Kill` destroys the entity as on any other), SetUserParameter (`"Heat 2"`). Output: OnFinished, fired when every emitter is done and the last particle has died.

## From code

```cpp
ParticleWorld& particles = *game->particles;

ParticleSystemHandle fire = particles.Spawn("particles/campfire.kfx", position, rotation,
                                            /*autoDestroy*/ false);
if (ParticleSystemInstance* fx = particles.Find(fire))
{
    fx->SetTransform(newPosition, rotation);
    fx->SetUserFloat("Heat", 2.0f);
    fx->Deactivate();
}
particles.Destroy(fire);

// One-shot: removed by itself once it completes
particles.Spawn("particles/explosion.kfx", hitPoint);
```

User parameters are system-level floats declared in the editor's System details and read in graphs with the User Parameter node. See [ParticleWorld](../api/particle-world.md).

## Editor

**File > New > Particle System**, or open a `.kfx`.

- **System** panel (left): the system, then each emitter with its properties, stages and renderers. Checkboxes enable and disable emitters, modules and renderers. **+ Module** or right-click adds modules to the selected stage. **+ Emitter** adds one from a template: Fountain, Sparks with lights, Fire, Smoke, Fireflies with lights, Trail, Debris meshes.
- **Details** panel (right): the selected item's settings. Curves and gradients are edited in place: drag keys, double-click to add, right-click to remove.
- **Graph** panel (under the preview): switch a value to Graph to create and show its graph. Tab or right-click adds nodes.
- **Preview**: Space play/pause, Ctrl+R restart, speed, Loop, Move (moves the system in a circle, for trails), Floor, F to frame. Day, Dusk and Night lighting; Night shows particle lights best. The status bar shows particle and light counts and graph errors.

**Edit > Remove Unused Graphs** deletes graphs no parameter uses.
