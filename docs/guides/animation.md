---
title: Animation
description: Skeletal animation with clips, blend trees and state machines, driven from game code.
sidebar:
  order: 10
---

Animated models are `.mdl` files with a skeleton, played by `SkinnedModelEntity`. Clips (`.anim`) are imported with the model: every animation in a glTF or FBX file becomes `<model>_<clip>.anim` next to it.

## Playing a clip

The simplest setup: set the entity's `AnimClip` key to a `.anim` and it loops. From code:

```cpp
model->SetAnimationClipPath("meshes/robot_walk.anim");
```

## Animation graphs

For anything more, use an animation graph (`.ag`). Create one with **File > New > Animation Graph** (or **New Asset > Animation Graph** in the Asset Browser), pick the skeletal model it animates, and set it as the entity's `AnimGraph`. The editor previews it on that model.

A graph is a node network ending in one **Output Pose** node:

| Node | |
| --- | --- |
| Play Clip | plays a `.anim`. Inputs: Speed. Outputs: Pose, Progress (0-1). |
| Bind Pose | the model's rest pose |
| Blend | mixes A and B by Alpha |
| Blend Space 1D | blends up to four poses by a value, each placed at a threshold |
| Additive | adds the difference between a pose and the bind pose on top of a base |
| Layer Blend | blends a layer over a base only from one bone down, e.g. the upper body |
| Select by Bool, Select by Int | picks a pose and cross-fades when the choice changes |
| State Machine | one state at a time, with transitions. Each state has its own graph. |
| Ragdoll | physics pose from the model's bone colliders (see below) |
| Float, Bool, Int Parameter | values set by game code |
| Math, Compare, Logic, Map Range | arithmetic on parameters |

### State machines

Double-click a State Machine node to edit its states:

- right-click to add a state
- Shift+drag from one state to another (or right-click > Make Transition) to add a transition
- double-click a state to edit its graph
- the bar above the canvas leads back up (Alt+Up)

A transition has a cross-fade duration, an optional exit time (wait until the state's main clip is that far through, 0-1) and conditions. All conditions must pass. Transitions are checked in order and at most one fires per frame. A transition from **Any** state can fire from every state.

Condition operators: `IsTrue`, `IsFalse`, `Greater`, `Less`, `GreaterEqual`, `LessEqual`, `Equal`, `NotEqual`, `Triggered`.

Entering a state restarts its clips and nested state machines. A transition that interrupts a cross-fade blends from the current pose. While the preview plays, the active state is outlined and each state shows its blend weight.

### Ragdolls

A **Ragdoll** node simulates the model's bone colliders (set up in the Model tab) while its pose reaches the output with any weight. Its Pose input is where the simulation starts from. Usually it sits in its own state:

1. Add a `Ragdoll` state to the state machine and put a Ragdoll node in its graph, fed by the pose it should fall from.
2. Add a transition from Any state to it on a bool, e.g. `Dead IsTrue`, and one back on `Dead IsFalse`.
3. Call `SetAnimBool("Dead", true)` from code.

When the ragdoll starts, the bone colliders become dynamic bodies and keep the speed the animation gave them. Each collider's bone is joined to the nearest parent bone that has a collider, with ball joints limited by ConeAngle and TwistAngle (degrees, around the rest pose). Damping slows the limbs' spinning. Bones without a collider keep the start pose. The parts of one ragdoll don't collide with each other.

When the Ragdoll node stops reaching the output (after the transition back has faded out), the colliders return to following the animation and the entity is where it was, as if the ragdoll never happened. The entity's own position doesn't follow the ragdoll.

`IsRagdollActive()` tells whether one is running. A model without bone colliders, or a Dynamic one, logs a warning and the node passes its input through.

## Driving it from code

```cpp
model->SetAnimFloat("Speed", Vector3Length(velocity));
model->SetAnimBool("Grounded", grounded);
if (jumped)
    model->SetAnimTrigger("Jump");
```

| Call | |
| --- | --- |
| `SetAnimFloat`, `SetAnimBool`, `SetAnimInt` | set a parameter by name |
| `SetAnimTrigger` | set a trigger. It stays set until a transition that waits for it fires. |
| `GetSocketModelMatrix(name, matrix)` | a socket's transform in the current pose, in model space |
| `SetChildAnimation(child, path)` | play a clip or graph on an attached child model |
| `SetChildAnimFloat` / `Bool` / `Int` / `Trigger` | parameters of a child's graph |

Parameter names can't contain spaces. Conditions can test parameters that have no parameter node in the graph.

## Debugging

In debug builds **F3** toggles the animation debug view. The same key also cycles the default player's movement mode.

:::note
Older `.kagraph` files (a simple state machine without blending) still load. New graphs should be `.ag`.
:::
