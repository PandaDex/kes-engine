---
title: Project layout
description: The folders and files that make up a KES game, and how CMake turns them into a runnable build.
sidebar:
  order: 2
---

The example game in `game/` is the template. A game has four parts:

```
game/
  kes.kproject        project file: name, company, version, startup map
  CMakeLists.txt      the executable and its kes_add_game() call
  src/                C++ code: main.cpp and your entities
  content/            everything the game loads at runtime
  config/             default settings, input map, UI config
  editor/             generated entity definitions for the editor (optional)
  platform/gdk/       MicrosoftGame.config.in and logos (GDK builds only)
```

## The project file

```txt
Project {
    Name="KES"
    Company="KES"
    Version="1.0.0.0"
    AssetRoot="content"
    StartupMap="maps/startup.fmapc"
}
```

| Key | Used for |
| --- | --- |
| `Name` | window title, package name, part of the player's data folder |
| `Company` | the player's data folder: `%APPDATA%\<Company>\<Name>\` on Windows, `~/.local/share/<Company>/<Name>/` on Linux |
| `Version` | build and package version, four numbers |
| `AssetRoot` | the content folder, relative to the `.kproject`. The editor scans it for assets. |
| `StartupMap` | the compiled map the game opens, relative to the content folder. Empty means `ENGINE_STARTUP_MAP`. |
| `EntityDefPaths` | editor only: folders with the project's `.dec` files, `;`-separated. Default `editor`. |

CMake reads `Name`, `Company`, `Version` and `StartupMap` at configure time and compiles them into the executable. Editing the `.kproject` re-runs CMake on the next build. The cache variables `KES_PROJECT_NAME`, `KES_PROJECT_PUBLISHER` and `KES_PROJECT_VERSION` override the file for one build folder.

The editor opens this file with **File > Open Project**.

## CMakeLists.txt

```cmake
add_executable(game WIN32 src/main.cpp)
target_link_libraries(game PUBLIC engine)
set_property(TARGET game PROPERTY CXX_STANDARD 20)
bundle_runtime_libs(game)

kes_add_game(game
    PROJECT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/kes.kproject"
    CONTENT_DIR  "${CMAKE_CURRENT_SOURCE_DIR}/content"
    CONFIG_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/config"
    GDK_DIR      "${CMAKE_CURRENT_SOURCE_DIR}/platform/gdk")
```

`bundle_runtime_libs` copies the engine's shared libraries (engine, RmlUi, Tracy) next to the executable.

`kes_add_game` does the rest:

- compiles every `.slang` file under `CONTENT_DIR` for each enabled renderer
- copies the content, the engine assets, the compiled shaders and `config/` next to the executable on every build
- bakes the project info into the executable
- adds a `<target>_dec` target that generates the editor's entity definitions from your headers
- adds the `kes_package` target
- copies the Crashpad handler next to the executable

| Argument | Meaning |
| --- | --- |
| `CONTENT_DIR` | required. The content folder. |
| `PROJECT_FILE` | the `.kproject`. Without it, the only `*.kproject` next to `CONTENT_DIR` is used, if there is one. |
| `CONFIG_DIR` | the `config/` folder |
| `GDK_DIR` | `MicrosoftGame.config.in` and logos. Required when `KES_PLATFORM=GDK`. |
| `ENTITY_SOURCE_DIR` | headers scanned by `dec-gen`. Default `src/` next to the `CMakeLists.txt`. |
| `EXTRA_CONTENT_DIRS` | other content folders copied in first, for samples that reuse another game's maps. Not packaged. |
| `NO_PACKAGE` | skip `kes_package`. Only one game per build can own it. |

`samples/ui/CMakeLists.txt` is an example of a second executable that uses `EXTRA_CONTENT_DIRS` and `NO_PACKAGE`.

## Content

Everything under `content/` is loaded by path relative to that folder: `maps/startup.fmapc`, `materials/brick.mat`, `sounds/door.snd`. The editor puts new files in these folders by default:

| Folder | Contents |
| --- | --- |
| `maps/` | `.fmap` sources and compiled `.fmapc` |
| `meshes/` | `.kmodel`, plus `.kanim` clips imported with them |
| `materials/` | `.mat` |
| `textures/` | `.ktex`, `textures/environments/` for `.kenv` skies |
| `sounds/` | `.snd` |
| `particles/` | `.kfx` |
| `physics/` | `.physmat` |
| `shaders/` | `.shader` descriptors and `.slang` sources |
| `ui/` | `.rml` documents and `.rcss` style sheets |
| `localization/` | one `.po` file per language |

The folders are conventions. The engine and the editor find assets by extension anywhere under the content root. See [Assets](../guides/assets.md).

Engine assets (default UI style sheet, fonts, shaders) are copied into `content/engine/` at build time. Don't put your own files there.

## Config

| File | Contents |
| --- | --- |
| `DefaultGameSettings.ini` | default values for [GameSettings](../guides/settings.md): resolution, quality, volumes, language |
| `default.imap` | the [input map](../guides/input.md): actions and their bindings |
| `DefaultUi.ini` | [UI](../guides/ui.md) fonts, navigation and sounds |
| `TextureGroups.ini` | optional, project [texture groups](../guides/assets.md#texture-groups). Read by the editor when it cooks textures. |

These are defaults. Players' changes go to the user data folder (`GameSettings.ini`, `InputBindings.ini`), never to these files. Packaged builds compile `config/` into the executable (`KES_EMBED_CONFIG`).

## main.cpp

```cpp
#include <SDL3/SDL_main.h>
#include "command_line.h"
#include "engine.h"
#include "file_paths.h"

int main(int argc, char* argv[])
{
    CollectPositionalCommandLineArguments(argc, argv);
    EngineSetCommandLine(argc, argv);

    EngineApp app = {};

    if (std::string map; CommandLineGetValue("map", map) && !map.empty())
        app.startupMap = map;

    // Register entity classes, a player class or a settings class here.

    if (!EngineStart(app))
        return 1;

    while (EngineTick(app))
    {
    }

    EngineShutdown(app);
    return app.exitCode;
}
```

The engine owns the window, the loop and every system. Game code runs inside entities and in callbacks on `EngineApp`. Third-party SDKs such as Steamworks or Discord belong in `main.cpp`, not in the engine.
