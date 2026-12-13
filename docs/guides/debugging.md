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

Their look is `engine/ui/on_screen_debug.rml` and `on_screen_debug.rcss` in the engine assets.

## Console

The key under Esc (`` ` ``) opens the console, in builds with debug tools. It shows the log and runs commands:

| Key | |
| --- | --- |
| Enter | run the line (`;` separates commands, quotes group words) |
| Tab | complete a command or variable name |
| Up / Down | history |
| Esc | close |

Built in: `help [name]`, `find <text>`, `toggle <variable>`, `echo`, `clear`, `quit`, `map [name]`, `pause`, `ui_debugger`, `r_wireframe`, `r_disableocclusion`. A variable on its own prints its value; followed by a value it sets it.

Games add their own:

```cpp
#include "console.h"

ConsoleRegisterCommand("give", "Give an item", [](const ConsoleArgs& args) { /* args[0]... */ });
ConsoleRegisterVariable("g_speed", "Player speed", &speed);          // bool, int, float or std::string
ConsoleRegisterVariable("g_god", "God mode", &god, [] { OnGodChanged(); });
ConsolePrint("Done", ConsoleLineType::Warning);
```

The layout is `engine/ui/console.rml` and `console.rcss`. The document needs elements with the ids `log` and `input`; `suggestions` is optional. F7 reloads them.

## Debug hotkeys

Available when the engine is built with `KES_DEBUG_TOOLS` (on by default, off in packaging presets and the Shipping profile):

| Key | |
| --- | --- |
| F1 | wireframe |
| ` | console |
| F3 | cycle the default player's movement mode (walking, flying, noclip) |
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
