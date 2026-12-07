---
title: Engine
description: EngineApp, the engine lifecycle, map loading, input modes, pause and registration functions.
sidebar:
  order: 1
---

```cpp
#include "engine.h"
```

## Lifecycle

```cpp
bool EngineStart(EngineApp& app);
bool EngineTick(EngineApp& app);
void EngineShutdown(EngineApp& app);
```

| Function | |
| --- | --- |
| `EngineStart` | creates the window, renderer, audio, UI and world, then loads the startup map. Returns false on failure; the player has been told why and everything is already shut down. |
| `EngineTick` | runs one frame: events, fixed steps, update, render. Returns false when the game should exit. |
| `EngineShutdown` | tears everything down |

```cpp
void EngineSetCommandLine(int argc, const char* const* argv);
```

Stores the command line for the engine. Call before `EngineStart`. See [Command line](../reference/command-line.md).

```cpp
void EngineSetProjectStartupMap(const char* mapName);
void EngineSetProjectInfo(const char* name, const char* company, const char* version);
```

Called by code `kes_add_game` generates from the `.kproject`. You don't normally call them.

## EngineApp

The engine's state. Create one zero-initialized and keep it alive for the whole run.

| Field | |
| --- | --- |
| `AppConfig config` | startup defaults: window size and mode, base render resolution, vsync, frame rate limit, preferred renderer. Set before `EngineStart`. Player settings override them. |
| `AppWindow window` | the window, see [Camera and window](camera-and-window.md) |
| `InputState input` | input state and actions |
| `std::unique_ptr<IRenderer> renderer` | the active backend |
| `UiSystem ui` | HTML/CSS UI |
| `Camera camera` | the main camera |
| `SceneState sceneState` | flat ambient colour (`ambient`), extra exposure multiplier (`exposure`) |
| `World world` | the level |
| `int exitCode` | non-zero after a fatal error. Return it from `main`. |
| `float fixedDt` | fixed step length, `1/50` by default |
| `std::string startupMap` | map loaded by `EngineStart`. Empty = the project's `StartupMap`. |

Callbacks, set before `EngineStart`:

| Callback | |
| --- | --- |
| `onMapLoadBegin(EngineApp&, const std::string& mapName)` | a queued load is about to run. One more frame is drawn after this, so show a loading screen here. |
| `onMapLoaded(EngineApp&, const std::string& mapName, bool loaded)` | the load finished |
| `onLanguageChanged(EngineApp&)` | the language changed and UI documents were reloaded. Document pointers from before are invalid. |

### AppConfig

| Field | Default | |
| --- | --- | --- |
| `windowWidth`, `windowHeight` | 1280, 720 | |
| `windowMode` | `Windowed` | |
| `renderWidth`, `renderHeight` | 1920, 1080 | base internal resolution |
| `vsync` | true | |
| `frameRateLimit` | 0 | 0 = unlimited |
| `renderer` | `Auto` | `RendererBackend::Vulkan`, `D3D11` or `Auto` |

## Registration

Call before `EngineStart`.

```cpp
template<typename T>
void EngineRegisterEntityClass(EngineApp& app, const std::string& className);
void EngineRegisterEntityClass(EngineApp& app, const std::string& className, EntityFactoryFunction factory);
```

Lets maps create `T` by class name. The template needs `T` to be default constructible; use the factory form otherwise. `EntityFactoryFunction` is `std::function<Entity*(EntityManager&, GameContext&)>`.

```cpp
template<typename T>
void EngineRegisterPlayerClass(EngineApp& app, const std::string& className);
void EngineSetPlayerClass(EngineApp& app, const std::string& className);
```

Registers `T` and makes it the player class. `T` is constructed from `(Camera&, InputState&)`, `(InputState&)` or `()`, whichever it supports.

```cpp
template<typename T>
void EngineSetGameSettingsClass(EngineApp& app);
```

Uses a `GameSettings` subclass for the settings object. See [GameSettings](game-settings.md#subclassing).

## Maps

```cpp
void EngineLoadMap(EngineApp& app, const std::string& mapName);
```

Queues a map load at the end of the frame, with `onMapLoadBegin`, a loading frame, the load, a GPU upload of the level, and `onMapLoaded`. If the map fails to load, the current level stays.

## Input mode and cursor

```cpp
enum class InputMode { GameOnly, GameAndUI, UIOnly };

void EngineSetInputMode(EngineApp& app, InputMode mode);
InputMode EngineGetInputMode(const EngineApp& app);
void EngineSetShowMouseCursor(EngineApp& app, bool show);
```

| Mode | Cursor | Game input | UI |
| --- | --- | --- | --- |
| `GameOnly` | hidden, locked, raw motion | everything | no input |
| `GameAndUI` | visible, free | keys, buttons, gamepad; no mouse look | mouse and keyboard |
| `UIOnly` | visible, free | actions read as idle | mouse and keyboard |

`EngineSetShowMouseCursor` applies to the two UI modes.

## Pause

```cpp
void EngineSetPaused(EngineApp& app, bool paused);
bool EngineIsPaused(const EngineApp& app);
```

Stops entity updates and physics and pauses audio except music and UI sounds. Rendering and UI continue.

## Window

```cpp
void EngineSetWindowTitle(EngineApp& app, const char* title);
void EngineToggleFullscreen(EngineApp& app);
```

`EngineToggleFullscreen` switches between windowed and the preferred fullscreen mode and saves it. Alt+Enter calls it.

## Accessors

```cpp
GameSettings& EngineGetGameSettings(EngineApp& app);
UiSystem& EngineGetUi(EngineApp& app);
```
