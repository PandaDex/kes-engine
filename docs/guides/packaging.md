---
title: Packaging
description: Build shippable packages with the Build Launcher or the kes_package target; paks, symbols, platforms and renderers.
sidebar:
  order: 17
---

## Build Launcher

The Build Launcher (`tools/bin/kesBuildLauncher`) and its command-line twin `kesbuild` run build **profiles**. A profile is one recipe: platform, configuration, engine features, renderers, packaging options, extra CMake arguments, and whether to start the game afterwards. Profiles are JSON files in `build-profiles/`, so they can be committed and shared.

The stock profiles:

| Profile       | Makes                                                                               |
| ------------- | ----------------------------------------------------------------------------------- |
| Development   | Debug build with loose content next to the exe; starts it                           |
| Shipping      | Release package with paks and the crash reporter, no debug tools                    |
| Debug Pak     | Debug package with paks, no crash reporter, symbols and debug runtime in the folder |
| Release Loose | Release package with loose content                                                  |
| Profiling     | RelWithDebInfo package with Tracy                                                   |

Each profile builds into its own folder (`out/build/profile-<name>`), because most options are configure-time. Switching profiles never reconfigures another profile's build. The **Commands** tab shows the exact `cmake` commands a profile runs, and the editor warns about combinations that can't work. Select several profiles and **Build Selected** runs them in order.

```sh
kesbuild --list
kesbuild "Debug Pak" "Release Loose"     # in order; --keep-going continues after a failure
kesbuild Shipping --dry-run              # print the commands only
kesbuild path/to/profile.json --no-launch
```

## The kes_package target

Under the hood a profile configures a build folder and builds `kes_package`. You can do the same by hand:

```sh
cmake --preset package-windows
cmake --build out/build/package-windows --config Release --target kes_package
```

Output goes to `out/package/` (`KES_PACKAGE_DIR`):

| Platform | Staged folder     | Package                                                                             |
| -------- | ----------------- | ----------------------------------------------------------------------------------- |
| Windows  | `<name>-windows/` | `<name>-windows-<version>.zip`                                                      |
| GDK      | `<name>-gdk/`     | `<name>-gdk-msixvc/*.msixvc` (made with makepkg, with the submission validator log) |
| Linux    | `<name>-linux/`   | `<name>-linux-<version>.tar.gz`                                                     |

The staged folder holds:

- the executable and its shared libraries
- `content/base_master.pak` and `base_000.pak`, `base_001.pak`, ...: game content and compiled game shaders, without `.slang`, `.slangnodes` or `.map` sources
- `content/engine_master.pak` and its archives: engine assets and shaders
- the Crashpad handler
- `config/`, unless it's compiled into the executable (`KES_EMBED_CONFIG`, on in the packaging presets)
- platform files (GDK: `MicrosoftGame.config` and logos)

### Package options

| Variable                        | Values                                                                                                           | Default                          |
| ------------------------------- | ---------------------------------------------------------------------------------------------------------------- | -------------------------------- |
| `KES_PACKAGE_CONTENT`           | `pak`, or `loose` (plain files under `content/`)                                                                 | `pak`                            |
| `KES_PACKAGE_FORMAT_<PLATFORM>` | `zip`, `tar.gz`, `msixvc` (GDK only), `folder`                                                                   | `zip` / `msixvc` / `tar.gz`      |
| `KES_PACKAGE_SYMBOLS`           | `archive` (separate zip, not shipped), `package` (next to the binaries), `both`, `none`                          | `archive`                        |
| `KES_PACKAGE_SUFFIX`            | appended to the package name so variants don't overwrite each other                                              | empty                            |
| `KES_PACKAGE_STRIP_SOURCES`     | leave shader and map sources out                                                                                 | `ON`                             |
| `KES_PAK_ARCHIVE_SIZE`          | largest pak data archive, in MB                                                                                  | `256`                            |
| `KES_PAK_COMPRESSION_LEVEL`     | zstd level for pak files, 1-22; `0` stores them uncompressed                                                     | `9`                              |
| `KES_PAK_PREVIOUS_DIR`          | content folder of a shipped build to keep the pak layout of, see [Small patches](#small-patches)                 | empty                            |
| `KES_PACKAGE_VC_RUNTIME`        | copy the MSVC runtime DLLs in. Debug builds get the debug runtime, which Microsoft doesn't allow redistributing. | `OFF`                            |
| `KES_EMBED_CONFIG`              | compile `config/` into the executable                                                                            | `OFF`, `ON` in packaging presets |

A package carries every other option its build folder was configured with: `KES_CRASH_REPORTER`, `KES_DEBUG_TOOLS`, `KES_PROFILING`, the renderer list. See [CMake options](../reference/cmake-options.md).

### Symbols

`<name>-<platform>-symbols-<version>.zip` is written next to the package. Keep it for every release you ship: a crash dump can only be read with the symbols of the exact same build. Don't ship it to players.

## Pak encryption

Set `KES_PAK_ENCRYPTION_KEY` to 64 hex characters and packaged paks are encrypted with it. The same key is compiled into the engine so it can read them. Generate one with `pak-tool <src> <out-dir> --name base --generate-key`.

In the Build Launcher, take the key from an environment variable (`KES_PAK_KEY` by default) rather than storing it in the profile, which would put it in a file you might commit.

Encryption keeps casual extraction out. It isn't signing and the key is inside the executable.

## Paks

Files in paks are compressed with zstd when it saves at least 1/16 of the file; the rest are stored as they are. Higher levels pack smaller but take longer to build. Files are decompressed as they load. The packaging log shows the result per pak (`Stored 1228 KiB as 442 KiB (35%)`).

A pak is `<name>_master.pak` (header, index and files up to 4 KB once compressed) plus data archives `<name>_000.pak`, `<name>_001.pak`, ... of at most `KES_PAK_ARCHIVE_SIZE` MB each. A file bigger than that gets an archive of its own. Splitting keeps Steam patches small: a change only touches the archives it lands in.

The name picks the tier. When two paks have the same path, the higher tier wins:

| Tier            | Names            |
| --------------- | ---------------- |
| patch (highest) | `patch_*`        |
| dlc             | `dlc_*`          |
| base            | `base`, `base_*` |
| engine (lowest) | `engine`         |

Names use lower case letters, digits, `_` and `-`. Within a tier the name that sorts last wins, so number patches (`patch_01`, `patch_02`). Game paks can override engine files.

Every `*_master.pak` in the content folder is mounted at startup; there's no list to keep. The log names each mounted pak, and notes when a pak overrides files from another pak in the same tier, when game paks override engine files, and any `.pak` that isn't a valid master or one of its archives (left-over v1 paks, for example).

A patch is a `patch_<nn>` pak with only the changed files.

### Small patches

Stores like Steam diff the files of each release, so a pak whose bytes shift around makes players download most of it again. To avoid that, keep the content folder of every release you ship (unzipped, outside `out/package/`, which packaging clears) and point `KES_PAK_PREVIOUS_DIR` at the last one, or set "Previous build" in the Build Launcher.

Each pak is then built against the previous build's pak of the same name:

- a file with the same path, size and CRC keeps its archive and offset, so archives with no changes stay byte-identical
- new and changed files are appended to the last archive, or to new ones
- removed and changed files leave unused space behind

When more than a quarter of the archive space would be unused, the pak gets a full layout instead and the log says the next patch will be large. A pak missing from the previous build (a new DLC) also gets a full layout. The previous build must use the same encryption key, or packaging stops. The log shows the layout of each pak:

```txt
Layout: incremental, 36 file(s) kept in place, 55 written (0 KiB appended), 0 KiB of 1129 KiB archive space unused
```

Files up to 4 KB live in the master file, which is rewritten every build.

### DLC

Every folder in the game's `content/dlc/` is a DLC. `content/dlc/winter/` becomes `dlc_winter_master.pak` and its archives, and stays out of the base pak. Files keep their paths (`dlc/winter/maps/snow.mapc`), so references work the same in the editor, in development builds and in packages. DLC adds files; replacing base files is what patches are for.

- Folder names use lower case letters, digits, `_` and `-`. Anything else, or a file directly in `content/dlc/`, stops packaging.
- Packaging warns when base content mentions a `dlc/<name>/` path: that reference breaks for players without the DLC. The check is a text search, so it can miss paths built at runtime.
- Loose packages keep `content/dlc/` as it is.

## pak-tool

```sh
pak-tool <source-dir> <output-dir> --name <name> [--archive-size <MB>] [--compression <0-22>] [--previous <dir> [--repack]] [--encrypt <hex-key> | --generate-key]
pak-tool --unpack <name>_master.pak <output-dir> [--decrypt <hex-key>]
pak-tool --verify <name>_master.pak [--decrypt <hex-key>]
pak-tool --strip-texture-sources <dir>
pak-tool --find-references <dir> <text>...
```

`kes_package` runs it for you. It's useful for inspecting a package or building extra paks (DLC, patches). Packing replaces the master and removes archives of that name left over from a bigger earlier build. `--previous` builds against `<dir>/<name>_master.pak` (the output folder may be that same folder), and `--repack` forces a full layout anyway. Unpacking checks each file's CRC. `--verify` checks every archive's CRC and every file's CRC after decompression, lists what's damaged and exits with 2 if anything is. The engine offers the same check as `VerifyPakFile`, e.g. for a "verify game files" option.

## Platforms

`KES_PLATFORM` picks the target at configure time:

| `KES_PLATFORM`                 | Builds               | Defines                                               |
| ------------------------------ | -------------------- | ----------------------------------------------------- |
| `Windows` (default on Windows) | Win32 desktop        | `PLATFORM_WINDOWS`                                    |
| `GDK`                          | Microsoft GDK for PC | `PLATFORM_WINDOWS`, `PLATFORM_GDK`, `_GAMING_DESKTOP` |
| `Linux` (default on Linux)     | Linux desktop        | `PLATFORM_LINUX`                                      |

The defines are public on the engine target, so game code can use them.

### GDK

- Needs the Microsoft GDK installed, found through the `GameDKCoreLatest` / `GameDK` environment variables. Override with `-DKES_GDK_ROOT=".../Microsoft GDK/<edition>"`. x64 only.
- The engine calls `XGameRuntimeInitialize()` at startup. If Gaming Services are missing or outdated, the player sees a message and the game exits.
- `platform/gdk/MicrosoftGame.config.in` is filled in by CMake and copied next to the exe with the logos, also for development builds.
- Identity: `KES_GDK_IDENTITY_NAME`, `KES_GDK_PUBLISHER`, `KES_GDK_MSA_APP_ID`, `KES_GDK_TITLE_ID`. The placeholders work locally; set the Partner Center values before submission. `Name`, `Version` and `Company` come from the `.kproject`.
- Presets: `gdk-x64-debug`, `gdk-x64-release`, `package-gdk`.

## Renderer backends

| Backend  | Platforms           |
| -------- | ------------------- |
| `vulkan` | Windows, GDK, Linux |
| `d3d11`  | Windows, GDK        |

The backends compiled in are set per platform, in priority order:

```txt
KES_RENDERERS_WINDOWS = "vulkan;d3d11"
KES_RENDERERS_GDK     = "d3d11"
KES_RENDERERS_LINUX   = "vulkan"
```

The first entry is the default. The others can be chosen at runtime and are tried in order if the chosen one fails to start. A single entry forces that backend and the other isn't compiled at all. `KES_ALLOW_RENDERER_SELECTION=OFF` always uses the first entry and keeps the rest as fallbacks.

At runtime, highest priority first:

1. command line: `-renderer=d3d11`
2. environment variable: `KES_RENDERER=vulkan`
3. game code: `app.config.renderer = RendererBackend::D3D11;` before `EngineStart`
4. the player's `PreferredRenderer` setting
5. the first entry of the list

## Linking

The engine is a shared library by default (`engine.dll` / `libengine.so`, `KES_ENGINE_SHARED`). RmlUi and Tracy are shared libraries next to it, so game code and the engine use one instance of each. `bundle_runtime_libs(target)` copies them next to the executable. `-DKES_ENGINE_SHARED=OFF` builds a static library instead.

On Windows every engine function is exported, but data is not: a global variable or static data member declared in an engine header can't be used from game code. Engine headers expose functions instead.
