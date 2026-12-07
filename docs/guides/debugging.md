---
title: Debugging
description: Logging, on-screen messages and the debug hotkeys.
sidebar:
  order: 16
---

## Logging

```cpp
#include "logger.h"

GameLog("Door opened");
GameLogf("Player health: %d", health);
```

`EngineLog` and `EngineLogf` are the same for engine code. Lines go to the log file (`GetCurrentLogFilePath()`) and, in profiling builds, to Tracy's message list. The first lines of every log identify the build:

```
Build: kes 1.0.0.0 (db344c6956, Release, Windows)
```

A `-dirty` suffix on the commit means the build had local changes.

## On-screen messages

Messages in the top-left corner, newest on top, like Unreal's `AddOnScreenDebugMessage`:

```cpp
#include "on_screen_debug.h"

AddOnScreenDebugMessage(-1, 5.0f, DebugMessageType::Warning, "Door has no target");
AddOnScreenDebugMessagef(42, 0.0f, DebugMessageType::Info, "Speed %.1f m/s", speed);
```

| Argument | |
| --- | --- |
| `key` | -1 adds a new line. Any other value replaces the line with that key, for values printed every frame. |
| `seconds` | how long it stays. 0 shows it for one frame. |
| `type` | `Info` (blue), `Warning` (orange), `Error` (red) |

`RemoveOnScreenDebugMessage(key)` and `ClearOnScreenDebugMessages()` remove them. All of these can be called from any thread. At most 40 lines are shown.

They only appear in builds with debug tools (`KES_DEBUG_TOOLS`). In other builds the calls do nothing, so they can stay in the code.

## Debug hotkeys

Available when the engine is built with `KES_DEBUG_TOOLS` (on by default, off in packaging presets and the Shipping profile):

| Key | |
| --- | --- |
| F1 | wireframe |
| F3 | animation debug view; also cycles the default player's movement mode (walking, flying, noclip) |
| F4 | switch between `GameOnly` and `GameAndUI` input modes |
| F5 | occlusion culling on/off |
| F7 | reload UI documents, `DefaultUi.ini` and `.po` files |
| F8 | RmlUi element inspector |

## Debug command-line flags

Also only with `KES_DEBUG_TOOLS`:

| Flag | |
| --- | --- |
| `-debug-crash` | crash before the window opens, to test crash reporting |
| `-debug-crash-upload` | grant crash upload consent for this run |
| `-debug-gpu-fault=<frame>` | simulate a fatal GPU error on that frame |

## Graphics debugging

Vulkan validation layers are enabled in debug builds when the Vulkan SDK is installed. Use `-renderer=d3d11` or `-renderer=vulkan` to compare backends when something renders differently.
