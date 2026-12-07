---
title: KES Engine
description: A C++20 game engine with Vulkan and D3D11 renderers, a brush level editor and an asset pipeline.
---

KES is a game engine written in C++20 on top of SDL3. It renders with Vulkan or Direct3D 11 and runs on Windows (including GDK for PC) and Linux.

A game is a small executable that links the engine, plus a content folder and a `.kproject` file. Levels are built in the KES Editor, a Hammer-style brush editor that also edits models, materials, particles, animation graphs, input maps and translations.

:::caution
The engine is entering beta. The API is settling down, but breaking changes still happen between versions.
:::

## Where to start

- [Building](getting-started/building.md) the engine, the editor and the example game.
- [Project layout](getting-started/project-layout.md) of a game: what goes where and how CMake picks it up.
- [Your first entity](getting-started/first-entity.md): write a C++ entity, place it in a map and run it.

## Documentation

The guides explain how each system works and how to use it from a game:

| Area | Pages |
| --- | --- |
| Gameplay | [Entities](guides/entities.md), [MapScript](guides/mapscript.md), [Physics](guides/physics.md), [Animation](guides/animation.md), [Input](guides/input.md) |
| Content | [KES Editor](guides/editor.md), [Assets](guides/assets.md), [Shaders](guides/shaders.md) |
| Graphics | [Rendering](guides/rendering.md), [Post processing](guides/post-processing.md), [Particles](guides/particles.md) |
| Audio and UI | [Audio](guides/audio.md), [UI](guides/ui.md), [Localization](guides/localization.md) |
| Runtime | [Settings and window](guides/settings.md), [Debugging](guides/debugging.md), [Profiling](guides/profiling.md), [Crash reporting](guides/crash-reporting.md) |
| Shipping | [Packaging](guides/packaging.md) |

The [reference](reference/file-formats.md) section lists file formats, built-in entities, command-line options and CMake options. The [API reference](api/index.md) covers the C++ classes and functions game code uses.

## Features

- PBR shading, HDR, image-based ambient light from a gradient sky or an `.hdr` environment
- Clustered point and spot lights (up to 4096 a frame), up to 4 directional lights
- Cascaded sun shadows and a cached shadow atlas for local lights
- Clustered decals, fog volumes, LODs, CPU occlusion culling
- BC texture compression with texture groups
- Post processing: bloom, auto exposure, colour grading, tonemappers, SSAO, contact shadows, SSR, depth of field, motion blur, sharpening, post-process volumes
- MSAA, FXAA, CMAA2 and TAA
- CPU particle system with particle lights
- Rigid bodies and a character mover on Box3D
- Skeletal animation with blend trees and state machines
- Audio mixer with Steam Audio spatialization (HRTF, occlusion, reflections)
- HTML/CSS UI through RmlUi, with gamepad navigation
- Key-based localization with `.po` files
- `.pak` archives with optional encryption
- Tracy profiling and Crashpad crash reports
