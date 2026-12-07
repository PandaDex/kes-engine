---
title: Math
description: Vector2, Vector3, Transform and the free math helpers.
sidebar:
  order: 17
---

```cpp
#include "engine_types.h"
```

## Vector2, Vector3

Plain structs of floats: `x`, `y` (and `z`), zero by default.

| Member | |
| --- | --- |
| `+`, `-`, `* float`, `/ float`, `+=`, `-=`, `*=` | division by 0 gives a zero vector |
| `float Length() const`, `float LengthSq() const` | |
| `Normalized() const` | zero vector for zero length |
| `static float Dot(a, b)` | |
| `static float Distance(a, b)`, `static float DistanceSq(a, b)` | |
| `static Lerp(a, b, t)` | |
| `static Vector3 Cross(a, b)` | Vector3 only |
| `static Vector3 Reflect(direction, normal)` | Vector3 only |

`float * Vector` also works.

Free functions for `Vector3`:

| Function | |
| --- | --- |
| `Vector3Dot(a, b)`, `Vector3Cross(a, b)` | |
| `Vector3Length(v)`, `Vector3LengthSq(v)` | |
| `Vector3Normalize(v)` | |
| `Vector3DirectionFromRotation(rotation)` | unit forward vector for a `{ pitch, yaw, roll }` rotation. Yaw 0 faces +Z; negative pitch looks down. |

## Transform

```cpp
struct Transform
{
    Vector3 position;
    Vector3 rotation;              // radians
    Vector3 scale = { 1, 1, 1 };
};
```

## Scalars

`ClampFloat(v, min, max)`, `LerpFloat(a, b, t)`, `ClampInt(v, min, max)`.

## Coordinate system

Left-handed, Y up, meters. With zero rotation an entity faces +Z, +X is to its right.
