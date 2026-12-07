# Tools and Asset Pipeline

This document describes the current content workflow from source assets to runtime loading.

## Runtime Content Model

At runtime, the engine resolves assets relative to `ENGINE_CONTENT_DIRECTORY`, which defaults to `assets`.

Content can be provided in two ways:

- loose files inside the content directory
- `.pak` archives mounted from the same content directory

The engine mounts all `.pak` files found in the content directory during startup.

Examples with default configuration:

- loose file: `game.exe` next to `assets/maps/startup.map`
- packed content: `game.exe` next to `assets/game_data0.pak`

## Asset Path Resolution

Asset lookups are content-relative.

Examples:

- `meshes/startup.kmodel`
- `materials/startup.mat`
- `textures/ui/logo.ktex`
- `sounds/ambience/wind.snd`

Command-line override:

- `-assetpath <path>`
- `--assetpath <path>`
- `--assetpath=<path>`

This changes the content root used by both the engine and the importer tools.

## Project File

The editor project file is intentionally small:

```txt
Project
{
    Name = "KES"
    AssetRoot = "assets"
    StartupMap = "startup.map"
}
```

Key point:

- the project no longer defines per-type roots such as mesh root or texture root

Instead, the editor scans `AssetRoot` recursively and recognizes assets by extension.

## Editor Asset Discovery

The editor currently recognizes these asset kinds:

| Kind | Extension |
| --- | --- |
| mesh | `.kmodel` |
| material | `.mat` |
| texture | `.ktex` |
| sound | `.snd` |
| map | `.map` |
| prefab | `.prefab` |
| animation clip | `.kanim` |
| animation graph | `.kagraph` |

The default placement convention for new/imported files is:

| Kind | Default Directory |
| --- | --- |
| mesh | `meshes/` |
| material | `materials/` |
| texture | `textures/` |
| sound | `sounds/` |
| map | `maps/` |
| prefab | `prefabs/` |
| animation clip | `animations/` |
| animation graph | `animations/` |

These defaults are conventions, not discovery requirements.

## Platforms

The target platform is chosen at configure time with `KES_PLATFORM`:

| `KES_PLATFORM` | What it builds | Defines |
| --- | --- | --- |
| `Windows` (default on Windows) | plain Win32 desktop | `PLATFORM_WINDOWS` |
| `GDK` | Microsoft GDK for PC (desktop) | `PLATFORM_WINDOWS`, `PLATFORM_GDK`, `_GAMING_DESKTOP` |
| `Linux` (default on Linux) | Linux desktop | `PLATFORM_LINUX` |

The defines are public on the engine target, so game code and tools can use them too.

### GDK (PC)

- needs the Microsoft GDK installed. It is found through the `GameDKCoreLatest`/`GameDK` environment variables; override with `-DKES_GDK_ROOT=".../Microsoft GDK/<edition>"`
- x64 only
- the engine calls `XGameRuntimeInitialize()` at startup (`engine/platform/platform_gdk.cpp`). If Gaming Services are missing or out of date, the player gets a message box and the game exits
- `game/platform/gdk/MicrosoftGame.config.in` is filled in by CMake and copied next to the exe together with the logos, because the Gaming Runtime needs them even for loose development builds
- identity settings: `KES_GDK_IDENTITY_NAME`, `KES_GDK_PUBLISHER`, `KES_GDK_MSA_APP_ID`, `KES_GDK_TITLE_ID` (placeholders work locally; set the Partner Center values before submission), plus `Name`, `Version` and `Company` from the game's `.kproject`
- default renderers: `KES_RENDERERS_GDK = "d3d11;vulkan"`
- Visual Studio presets: `gdk-x64-debug`, `gdk-x64-release`

## Renderer Backends

The engine has two renderer backends behind one interface (`IRenderer`, `engine/render_backend.h`):

| Backend | Platforms |
| --- | --- |
| `vulkan` | Windows, GDK, Linux |
| `d3d11` | Windows, GDK |

Which backends are compiled in is set per platform at configure time, in priority order:

```txt
KES_RENDERERS_WINDOWS = "vulkan;d3d11"   (default)
KES_RENDERERS_GDK     = "d3d11;vulkan"
KES_RENDERERS_LINUX   = "vulkan"
KES_RENDERERS_MACOS   = "vulkan"
KES_ALLOW_RENDERER_SELECTION = ON
```

- the first entry is the default renderer
- the other entries can be chosen at runtime and are used as automatic fallbacks if the chosen one fails to initialize
- a list with a single entry forces that renderer on the platform (no runtime selection; the other backend is not compiled or linked)
- `KES_ALLOW_RENDERER_SELECTION=OFF` always uses the first entry, keeping the others only as fallbacks

Examples:

```txt
cmake .. -DKES_RENDERERS_WINDOWS="d3d11;vulkan"   # D3D11 default, Vulkan selectable
cmake .. -DKES_RENDERERS_WINDOWS=vulkan           # force Vulkan on Windows
```

Runtime selection, highest priority first (only when selection is allowed):

1. command line: `game.exe -renderer=d3d11` (or `--renderer vulkan`)
2. environment variable: `KES_RENDERER=vulkan`
3. game code: `app.config.renderer = RendererBackend::D3D11;`
4. platform default (first entry of the list)

## Shaders

Shaders are written once in [Slang](https://shader-slang.org) and compiled at build time by `slangc` from `external/slang` (`cmake/KesShaders.cmake`). Nothing is compiled at runtime and the engine no longer depends on shaderc or d3dcompiler.

- engine shaders live in `engine/shaders/` and are deployed to `<exe>/content/engine/shaders/`
- every `*.slang` file under `game/content/` is compiled and deployed next to its source in `<exe>/content/`
- each file is compiled once per stage for every enabled backend:

```txt
shaders/foo.slang -> shaders/foo.vs.spv  shaders/foo.ps.spv    (Vulkan, SPIR-V 1.3)
                     shaders/foo.vs.dxbc shaders/foo.ps.dxbc   (D3D11, SM 5.0)
```

Writing a shader:

- entry points are `[shader("vertex")] vsMain` and `[shader("fragment")] psMain`
- `#include "kes_common.slang"` for the engine constant buffers (`SceneCB`, `ModelCB`, `MaterialCB`), the mesh vertex input and the helpers `KesShadeMeshVertex`, `KesShadeMeshPixel` and `KesApplyFog`
- `engine/shaders/mesh_fallback.slang` is a good starting template
- files without entry points are include files: they are not compiled on their own, but editing one rebuilds the shaders around it
- `KES_TARGET_SPIRV` / `KES_TARGET_DXBC` are defined for the rare backend-specific line
- matrices are row-major, multiplied as `mul(vector, matrix)`

Reference the shader from a material through a `.shader` descriptor (`Source = "shaders/foo.slang"`, see `file-formats.md`). Compile errors show up as normal build errors.

Note: with Visual Studio generators, the first build after adding or removing a `.slang` file regenerates the project, and after a removal it can fail once. Build again and it goes through. Ninja does not have this problem.

## Shader Graph

Shader Graph is a node editor for Slang shaders with a live material preview. It is an editor tab in the KES Editor (source in `tools/kes-editor/src/modules/shaderGraph`): **File > New > Shader Graph**, or open a `.slangnodes` or `.mat`.

The preview compiles the shader that Export writes with slangc, against the engine's own `kes_common.slang` (the editor ships the engine shader sources in `content/engine/shaders` beside `kes-editor.exe`), and draws it with the engine renderer, so it looks as it will in game. slangc is found under `external/slang`, on `PATH`, in `VULKAN_SDK`, or through **File > Locate slangc**.

**Shader > Export Material** writes `materials/<name>.mat` and, when the graph drives the surface, `shaders/<name>.shader` and `shaders/<name>.slang` under the project's content folder. The shader is compiled by the next game build like any other. Graph sources (`.slangnodes`) are left out of paks.

Opening a `.mat` (File > Open, or double-click it in the Asset Browser) loads `<name>.slangnodes` from the same folder when there is one, otherwise it starts a new graph with the material's values, and Export Material then writes back to that `.mat`. Save the graph next to the material to keep its nodes.

## Localization Editor

The Localization tab in the KES Editor edits the `.po` files in `content/localization`. See [Localization](localization.md#localization-editor).

## KES Editor tabs

The KES Editor is the one editor for every asset type it can edit. Each open asset gets a tab with its own panels and toolbar; the menus of the current tab appear in the editor's menu bar, between File and Assets.

The map's 3D view and the model, animation, particle and material previews are drawn by the engine renderer (Vulkan, or D3D11 as a fallback), each view with its own renderer. The 2D map views, node graphs and the UI Preview still use Qt's OpenGL.

| Tab | Opens | New |
|---|---|---|
| Map | `.fmap` (always the first tab) | File > New > Map |
| Shader Graph | `.slangnodes`, `.mat` | File > New > Shader Graph |
| Model | `.kmodel`: sockets, colliders, child models, material slots, clip preview | |
| Animation Graph | `.ag` blend trees with state machines, previewed on the model the graph names | File > New > Animation Graph |
| Input Map | `.imap` | File > New > Input Map |
| Particle System | `.kfx`: emitter stacks, renderers (incl. lights), value graphs, live preview ([Particles](particles.md)) | File > New > Particle System |
| Localization | the project's `.po` files (opening any `.po` opens it) | Window > Localization |
| UI Preview | `.rml`, read-only: right-click > Preview in the Asset Browser (double-click still opens the text editor) | |

In the Animation Graph tab, double-click a State Machine node to edit its states: right-click to add a state, Shift+drag from one state to another (or right-click > Make Transition) to add a transition, and double-click a state to edit its graph. The bar above the canvas leads back up (also Graph > Up One Level, Alt+Up). The inspector edits the selected state or transition (blend time, exit time, conditions, order). While the preview plays, the active state is outlined and each state shows its blend weight. Copying a State Machine node copies only the node; the pasted one starts with a single state.

The UI Preview renders the document with RmlUi like the game: fonts and `DensityScale` from the project's `config/DefaultUi.ini`, `/engine/...` paths from the engine's assets, `#Key` text from the chosen `.po`. It reloads when the document, any style sheet, template or image it loads, the config or the `.po` changes. Pick a game resolution (scaled to fit) or Fit; F5 reloads. RmlUi warnings and errors go to the Problems dock. `onclick` actions only show their name in the status bar, and data models are not bound (the game registers them in code), so `data-*` bindings stay empty.

Editors are modules in `tools/kes-editor/src/modules`, registered in `modules/BuiltinModules.cpp`. A module is an `EditorModule` (the extensions it opens) plus an `EditorTab` (a `QMainWindow` with its own docks); see `src/framework/EditorModule.h` and `EditorTab.h`. The graph editors share `src/framework/graph`. Module tests are built as `forge_<name>_test`.

## Map Editor

The KES Editor (`tools/kes-editor`, `kes-editor.exe`) is a Qt 6 brush editor in the style of Hammer. It produces the maps the engine loads.

It needs Qt 6.4+ and links the engine, so the engine's CMake project builds it. The tools build (`cmake -S tools`) does that for you and copies it into `tools/bin`. The engine build also builds it when Qt is found (`KES_BUILD_EDITOR`):

```txt
cmake -S . -B out/build/dev -DQt6_DIR=<Qt>/msvc2022_64/lib/cmake/Qt6
cmake --build out/build/dev --config Release --target forge
```

Workflow:

1. **File > Open Project** (Ctrl+Shift+O) opens the game's `.kproject` (here `game/kes.kproject`). The KES Editor asks for one on first start and reopens it automatically afterwards. Maps go in `<AssetRoot>/maps`, materials are listed from `<AssetRoot>/materials`, and textures resolve from `<AssetRoot>` (or `<AssetRoot>/textures`). *File > Set Content Directory* still works without a project.
2. Build geometry with the Block tool and place engine entities (classes from `entities/kes.dec`).
3. Apply materials from the **Asset Browser** (bottom dock; it shows material thumbnails and hides compiled `*_c.*` / `.fmapc` files):
   - drag a `.mat` onto a face in the 3D view (hold Shift for the whole object) or onto an object in a 2D view; drag it onto a material field in Properties to set that field
   - click a material to make it current; right-click > Apply to Selection applies it to the selected solids (double-click opens it in Shader Graph, see below)
   - **Material tool** (Shift+A): click a face to apply, Shift+click for the whole object, Alt+click to pick a face's material, Ctrl+click to select faces
   - **Tool Options** of the Material tool: texture scale (world units per texel), offset and rotation for the selected faces
   - new blocks use the current material
4. Link entities on the **Outputs** tab of Properties: pick an output, a target entity and one of its inputs (MapScript, see [engine-api.md](engine-api.md#mapscript)). Links target the entity's GUID, which it gets when placed, so renaming entities keeps them.
5. Save the `.fmap` into `content/maps/`, then **F9** to build the `.fmapc` next to it.

### The editor as the asset hub

The KES Editor also imports, creates and opens every other asset type:

- **Import** (Assets > Import, Ctrl+Shift+I, the Asset Browser's *Import* button, or drop source files on the window or the browser) imports in the background, inside the editor. Models go to `meshes/` (with a `<model>_<clip>.kanim` per glTF/FBX animation), textures to `textures/`, sounds to `sounds/`. When the Asset Browser shows a subfolder, imports go there instead. Progress and errors appear in the Console.
- **New** (Assets > New, or the Asset Browser's *+ Add* menu) creates assets from templates: material, material opened in Shader Graph, UI panel / menu / HUD with sample content, UI stylesheet, and an empty map.
- **Browse**: the Asset Browser's path bar shows the current folder as breadcrumbs; click a folder to go there, click the `›` after it for its subfolders, or click the empty part of the bar to type a path (`content/textures/env`). Back/forward: the arrow buttons, Alt+Left/Right or the mouse side buttons; Alt+Up goes to the parent. Right-click a folder (tree or grid) > *Set Color* to colour it; colours are per user and per project (stored in the editor's settings, not in the content) and follow renames and moves. Textures show their image as the thumbnail, materials their colour/texture; the slider in the bottom bar sets the tile size.
- **Open**: double-click an asset (or right-click > Open in ...) to open it: maps, materials, shader graphs, models, animation graphs, input maps and `.po` files in an editor tab (see [KES Editor tabs](#kes-editor-tabs)); otherwise in the program set for its type: `.rml`/`.rcss`/shaders in VS Code with the game folder (the one holding `content/`) as the workspace (or Notepad), images and sounds in the system default app. Assets > Launch starts any of those programs on its own.

Extensions claimed by an editor module always open in the editor. For the rest, the type-to-program table is `kAssetEditors` in `tools/kes-editor/src/assets/AssetTypeMap.cpp` (`{"extension", "program"}`), next to the folders searched for the programs and the import rules. Templates are in `src/assets/AssetTemplates.cpp`. A program the editor can't find is asked for once and remembered.

Materials are the engine's own `.mat` files under the content folder. The editor shows their `BaseColor` and `BaseTexture` (`.ktex`, `.bmp`, `.png`, `.jpg`) in the 3D view, so what you see matches the game.

Headless build, for scripts (uses the nearest `.kproject` above the map):

```txt
kes-editor --compile game/content/maps/startup.fmap game/content/maps/startup.fmapc
```

## Asset Import

The importers are part of the KES Editor (source in `tools/kes-editor/importer`, entry point `ImportAsset` in `asset_import.h`). There is no standalone import tool; use the editor's Import command.

Supported imports:

| Source | Output |
| --- | --- |
| `.obj`, `.gltf`, `.glb`, `.fbx` | `.kmodel` |
| `.png`, `.jpg`, `.jpeg`, `.bmp`, `.tga` | `.ktex` |
| `.hdr` | `.kenv` |
| `.wav`, `.mp3`, `.ogg` | `.snd` |

FBX files are converted to glTF by `FBX2glTF` first. It is looked for next to the editor, in `FBX2GLTF_PATH`, and in `external/FBX2glTF` above the working directory or the editor's folder.

An `.hdr` import bakes the sky cube, the reflection cube and the ambient light up front, which takes about 20 seconds for a 4K image with a Debug build of the editor. Imported `.hdr` files go to `textures/environments`; set the result as a `SkyboxEntity`'s `Environment`.

## Sound Import Notes

When sound is imported:

- source audio is decoded first
- mono and stereo are supported
- runtime output is `.snd`
- `.snd` stores interleaved `float32` PCM samples

That means imported MP3/Ogg compression does not remain in the runtime asset.

## Pak Tool: `pak-tool`

`pak-tool` builds a `.pak` archive from a source directory. The engine build builds it (source in `tools/pakTool`).

Usage:

```txt
pak-tool <source-dir> <output.pak> [--encrypt <hex-key> | --generate-key]
pak-tool --unpack <input.pak> <output-dir> [--decrypt <hex-key>]
```

Examples:

```txt
pak-tool game/assets out/assets/game_data0.pak
pak-tool game/assets out/assets/game_data0.pak --generate-key
pak-tool game/assets out/assets/game_data0.pak --encrypt 001122...
```

Behavior:

- walks the source directory recursively
- stores files with normalized content-relative paths
- preserves the runtime folder layout inside the archive
- can create encrypted or unencrypted pak files

## Packaging

One command builds a shippable package:

```txt
Windows:  ./package.ps1 [windows] [gdk] [all]
Linux:    ./package.sh [linux]
```

Each target configures the `package-<target>` CMake preset, builds it in Release and runs the `kes_package` target. In an existing build directory you can run that target directly:

```txt
cmake --build <build-dir> --config Release --target kes_package
```

Output goes to `out/package/` (`KES_PACKAGE_DIR`):

| Target | Staged folder | Package (`KES_PACKAGE_FORMAT_<PLATFORM>`) |
| --- | --- | --- |
| windows | `<name>-windows/` | `<name>-windows-<version>.zip` |
| gdk | `<name>-gdk/` | `<name>-gdk-msixvc/*.msixvc` (makepkg, plus the submission validator log) |
| linux | `<name>-linux/` | `<name>-linux-<version>.tar.gz` |

Formats can be changed per platform: `zip`, `tar.gz`, `msixvc` (GDK only) or `folder`.

The staged folder contains:

- the executable and its runtime libraries
- `config/`, only when the build doesn't embed it (`KES_EMBED_CONFIG`, below)
- `content/game.pak`: game content plus compiled game shaders (no `.slang` sources)
- `content/engine.pak`: engine assets plus compiled engine shaders
- platform files (GDK: `MicrosoftGame.config` and logos)

Packs are encrypted when `KES_PAK_ENCRYPTION_KEY` is set (64 hex characters). The same key is compiled into the engine, so packaged builds can read them.

Any configuration can be packaged (`--config Debug` too), and these cache variables change what goes in:

| Variable | Values | Default |
| --- | --- | --- |
| `KES_PACKAGE_CONTENT` | `pak`, or `loose`: content as plain files under `content/`, the development layout. The engine reads loose files before paks. | `pak` |
| `KES_PACKAGE_SYMBOLS` | `archive` (separate `-symbols-<version>.zip`, not shipped), `package` (PDBs / debug info next to the binaries), `both`, `none` | `archive` |
| `KES_PACKAGE_SUFFIX` | appended to the package name, `<name>-<platform><suffix>`, so variants don't overwrite each other | empty |
| `KES_PACKAGE_STRIP_SOURCES` | leave `.slang`, `.slangnodes` and `.fmap` out | `ON` |
| `KES_EMBED_CONFIG` | compile the game's `config/` files (`DefaultGameSettings.ini`, `default.imap`, `DefaultUi.ini`, ...) into the exe and ship no `config/` folder. On in the `package-*` presets and in Build Launcher profiles that package; development builds leave it off and read the loose files. | `OFF` |
| `KES_PACKAGE_VC_RUNTIME` | copy the MSVC runtime DLLs into Windows packages. Debug builds get the debug runtime, which Microsoft doesn't allow redistributing, so only use that internally. | `OFF` |

Feature options such as `KES_CRASH_REPORTER`, `KES_DEBUG_TOOLS`, `KES_PROFILING` and `KES_RENDERERS_<PLATFORM>` apply as well; a package carries whatever the build folder was configured with. The [Build Launcher](#build-launcher) keeps those combinations as profiles.

Development builds don't use paks: content, engine assets, shaders and `config/` are copied loose next to the exe on every build. With `KES_EMBED_CONFIG` the `config/` files are compiled into the exe instead (`<target>_embedded_config.cpp` in the build folder, regenerated when a file changes) and no `config/` is copied, so the build folder runs like the package. The engine reads every `<exe>/config/<name>` through `ReadConfigFile` (`engine/embedded_config.h`), which returns the embedded copy when there is one. Players' changes never touch these files: settings go to `GameSettings.ini` and rebinds to `InputBindings.ini` in the user data folder. Games set this up with one call (see `game/CMakeLists.txt`):

```cmake
kes_add_game(game
    PROJECT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/kes.kproject"
    CONTENT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/content"
    CONFIG_DIR  "${CMAKE_CURRENT_SOURCE_DIR}/config"
    GDK_DIR     "${CMAKE_CURRENT_SOURCE_DIR}/platform/gdk")
```

`PROJECT_FILE` is optional; without it the only `*.kproject` next to `CONTENT_DIR` is used, if there is one. Its `Name`, `Company`, `Version` and `StartupMap` are read at configure time and compiled into the exe (`<target>_project.cpp` in the build folder, which calls `EngineSetProjectInfo` and `EngineSetProjectStartupMap`). Non-empty `KES_PROJECT_NAME`, `KES_PROJECT_PUBLISHER` and `KES_PROJECT_VERSION` cache variables override the file. Editing the `.kproject` re-runs CMake on the next build. With no project file or an empty `StartupMap`, the engine falls back to `ENGINE_STARTUP_MAP`.

Extra executables (samples, test games) use the same call with two more options. `EXTRA_CONTENT_DIRS` copies other content folders first, so they can reuse another game's maps (development layout only, and their shaders aren't compiled). `NO_PACKAGE` skips the `kes_package` target, which only one game per build can own. See `samples/ui/CMakeLists.txt`.

## Build Launcher

`tools/buildLauncher` builds `kesBuildLauncher` (a Qt 6 window) and `kesbuild` (the same thing on the command line). Both are built with the other Qt tools into `tools/bin`. Each **profile** is one build recipe: platform, configuration, engine features, renderers, profiler categories, packaging options, CMake generator and extra arguments, and whether to start the game afterwards. Profiles are JSON files in `build-profiles/`, so they can be committed and shared. On first start the launcher writes five stock profiles:

| Profile | What it makes |
| --- | --- |
| Development | Debug build with loose content next to the exe; runs it |
| Shipping | what `package.ps1` makes: Release, paks, crash reporter, no debug tools |
| Debug Pak | Debug package with paks, no crash reporter, PDBs and debug runtime in the folder |
| Release Loose | Release package with loose content |
| Profiling | Development (RelWithDebInfo) package with Tracy |

Every profile gets its own build folder (`out/build/profile-<name>`), because most options are configure-time; switching profiles never reconfigures another profile's build. The **Commands** tab shows the exact `cmake` commands a profile runs, and the editor flags combinations that can't work (a `msixvc` package for Windows, a malformed pak key) or need care (debug runtime in a package, an inline key). Select several profiles and use **Build Selected** to run them one after another.

```txt
kesbuild --list
kesbuild "Debug Pak" "Release Loose"      run profiles in order (--keep-going continues after a failure)
kesbuild Shipping --dry-run               print the commands only
kesbuild path/to/profile.json --no-launch
```

Pak keys can come from an environment variable (recommended, the default variable is `KES_PAK_KEY`) or be stored in the profile, which puts the key in a file you might commit.

## Pak Encryption

Pak encryption is optional.

Rules:

- unencrypted pak files load without any key
- encrypted pak files require a 64-hex-character key
- the runtime key comes from `ENGINE_PAK_ENCRYPTION_KEY_HEX`, set from the `KES_PAK_ENCRYPTION_KEY` CMake variable
- `pak-tool --generate-key` prints a generated key after packing
- the runtime accepts mixed encrypted and unencrypted pak files as long as encrypted ones have the correct key available

Important limitation:

- encryption hides asset bytes, but it is not authenticated signing or tamper-proof integrity

## Typical Workflow

Loose-file workflow:

1. Import source files into runtime asset formats under `assets/`.
2. Open the editor project.
3. The editor scans `AssetRoot` and shows recognized assets by extension.
4. Run the game against loose content.

Packed workflow:

1. Import source files into runtime asset formats under `assets/`.
2. Build one or more pak files from that asset directory.
3. Place the `.pak` files in the runtime content directory.
4. Set `ENGINE_PAK_ENCRYPTION_KEY_HEX` if encrypted pak files are used.
5. Run the game. The engine mounts all `.pak` files in the content directory at startup.

## Current Boundaries

The current pipeline is intentionally simple:

- import is explicit, not automatic background cooking
- `.pak` archives are supported, but there is no broader build/cook/package database yet
- the editor is extension-driven, not asset-database-driven

That keeps the workflow transparent, but it also means content authors are still working close to the engine's runtime formats.
