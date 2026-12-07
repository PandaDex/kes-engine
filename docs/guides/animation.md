---
title: Animation
description: Skeletal animation with clips, blend trees and state machines, driven from game code.
sidebar:
  order: 10
---

Animated models are `.kmodel` files with a skeleton, played by `SkinnedModelEntity`. Clips (`.kanim`) are imported with the model: every animation in a glTF or FBX file becomes `<model>_<clip>.kanim` next to it.

## Playing a clip

The simplest setup: set the entity's `AnimClip` key to a `.kanim` and it loops. From code:

```cpp
model->SetAnimationClipPath("meshes/robot_walk.kanim");
```

## Animation graphs

For anything more, use an animation graph (`.ag`). Create one with **File > New > Animation Graph** and set it as the entity's `AnimGraph`. The editor previews it on the model the graph names.

A graph is a node network ending in one **Output Pose** node:

| Node | |
| --- | --- |
| Play Clip | plays a `.kanim`. Inputs: Speed. Outputs: Pose, Progress (0-1). |
| Bind Pose | the model's rest pose |
| Blend | mixes A and B by Alpha |
| Blend Space 1D | blends up to four poses by a value, each placed at a threshold |
| Additive | adds the difference between a pose and the bind pose on top of a base |
| Layer Blend | blends a layer over a base only from one bone down, e.g. the upper body |
| Select by Bool, Select by Int | picks a pose and cross-fades when the choice changes |
| State Machine | one state at a time, with transitions. Each state has its own graph. |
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
