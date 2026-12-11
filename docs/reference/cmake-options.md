---
title: CMake options
description: Every configure-time option of the engine build, and the engine's compile-time defaults.
sidebar:
  order: 4
---

Pass with `-D<NAME>=<value>` when configuring. Most of them change what gets compiled, so changing one rebuilds a lot. The Build Launcher keeps a build folder per profile for that reason.

## Project

| Option | Default | |
| --- | --- | --- |
| `KES_PROJECT_NAME` | empty | overrides `Name` of the `.kproject` |
| `KES_PROJECT_PUBLISHER` | empty | overrides `Company` |
| `KES_PROJECT_VERSION` | empty | overrides `Version` (four numbers) |
| `KES_PLATFORM` | host | `Windows`, `GDK` or `Linux` |

## Features

| Option | Default | |
| --- | --- | --- |
| `KES_ENGINE_SHARED` | ON | engine as a shared library |
| `KES_DEBUG_TOOLS` | ON | debug hotkeys, on-screen messages, UI inspector, debug flags |
| `KES_CRASH_REPORTER` | ON | Crashpad minidumps |
| `KES_CRASH_DSN` | empty | Sentry-compatible DSN for uploads |
| `KES_STEAM_AUDIO` | ON when the SDK is in `external/steamaudio` | spatial audio |
| `KES_PROFILING` | OFF | Tracy |
| `KES_PROFILER_ON_DEMAND` | OFF | collect only while a viewer is connected |
| `KES_PROFILE_<CATEGORY>` | ON | per-category zones: `CORE`, `INPUT`, `WINDOW`, `RENDER`, `GPU`, `WORLD`, `ENTITIES`, `PHYSICS`, `ASSETS`, `AUDIO`, `IO`, `UI` |
| `KES_EMBED_CONFIG` | OFF | compile `config/` into the executable |
| `KES_PAK_ENCRYPTION_KEY` | empty | 64 hex characters; encrypts packaged paks |

## Renderers

| Option | Default | |
| --- | --- | --- |
| `KES_RENDERERS_WINDOWS` | `vulkan;d3d11` | backends in priority order; one entry forces it |
| `KES_RENDERERS_GDK` | `d3d11` | |
| `KES_RENDERERS_LINUX` | `vulkan` | |
| `KES_ALLOW_RENDERER_SELECTION` | ON | allow choosing at runtime. OFF always uses the first entry. |

## What gets built

| Option | Default | |
| --- | --- | --- |
| `KES_BUILD_EDITOR` | ON | KES Editor, when Qt 6.4+ is found |
| `KES_BUILD_SAMPLES` | ON | `samples/` |
| `KES_BUILD_TESTS` | ON | `tests/` |
| `KES_WARNINGS_AS_ERRORS` | OFF | |
| `KES_SANITIZE` | OFF | ASan and UBSan. Turns the crash reporter off. |

## Packaging

| Option | Default | |
| --- | --- | --- |
| `KES_PACKAGE_DIR` | `out/package` | |
| `KES_PACKAGE_FORMAT_WINDOWS` | `zip` | `zip`, `folder` |
| `KES_PACKAGE_FORMAT_GDK` | `msixvc` | `msixvc`, `zip`, `folder` |
| `KES_PACKAGE_FORMAT_LINUX` | `tar.gz` | `tar.gz`, `zip`, `folder` |
| `KES_PACKAGE_CONTENT` | `pak` | `pak` or `loose` |
| `KES_PAK_ARCHIVE_SIZE` | `200` | largest pak data archive in MB |
| `KES_PAK_COMPRESSION_LEVEL` | `9` | zstd level for pak files; `0` turns compression off |
| `KES_PAK_PREVIOUS_DIR` | empty | content folder of a shipped build; paks keep its layout |
| `KES_PACKAGE_SYMBOLS` | `archive` | `archive`, `package`, `both`, `none` |
| `KES_PACKAGE_SUFFIX` | empty | appended to the package name |
| `KES_PACKAGE_STRIP_SOURCES` | ON | leave `.slang`, `.slangnodes` and `.map` out |
| `KES_PACKAGE_VC_RUNTIME` | OFF | copy the MSVC runtime into Windows packages |

## GDK

| Option | Default | |
| --- | --- | --- |
| `KES_GDK_ROOT` | from the environment | GDK edition folder |
| `KES_GDK_IDENTITY_NAME` | `KES.Game` | letters, digits, `.` and `-` |
| `KES_GDK_PUBLISHER` | `CN=Publisher` | from Partner Center |
| `KES_GDK_MSA_APP_ID` | `PleaseChangeMe` | from Partner Center |
| `KES_GDK_TITLE_ID` | `FFFFFFFF` | from Partner Center |

## Compile-time defaults

`engine/engine_configuration.h` has defaults a build can override with a compile definition:

| Macro | Default | |
| --- | --- | --- |
| `ENGINE_CONTENT_DIRECTORY` | `"content"` | content folder next to the executable |
| `ENGINE_STARTUP_MAP` | `"maps/startup.mapc"` | used when the project has no `StartupMap` |
| `ENGINE_DEFAULT_PLAYER_CLASS_NAME` | `"EnginePlayerEntity"` | |
| `ENGINE_MAP_UNIT_SCALE` | `0.0254f` | meters per editor unit |
| `ENGINE_ALLOW_DEBUG_MODE` | 1 | set from `KES_DEBUG_TOOLS` |
| `ENGINE_PAK_ENCRYPTION_KEY_HEX` | `""` | set from `KES_PAK_ENCRYPTION_KEY` |
