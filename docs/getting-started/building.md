---
title: Building
description: Build the engine, the tools and the example game on Windows or Linux.
sidebar:
  order: 1
---

## Requirements

| | Windows | Linux |
| --- | --- | --- |
| Compiler | Visual Studio 2022 or newer (MSVC) | GCC with C++20 |
| Build tools | CMake 3.21+ | CMake 3.21+, Ninja |
| Graphics | Vulkan SDK 1.4.350 | Vulkan headers and loader (`libvulkan-dev`) |
| SDL | bundled | SDL 3.4.16, built and installed; pass its location with `-DCMAKE_PREFIX_PATH` |
| Tools | Qt 6.4+ | Qt 6.4+ |

Qt is only needed for the KES Editor and the Build Launcher. The engine and the game build without it.

Crash reporting on Linux also needs the libcurl and zlib development packages (`libcurl4-openssl-dev zlib1g-dev` on Debian). Without them CMake prints a warning and builds without it.

## Get the source

Most third-party code is in git submodules (Tracy, RmlUi, FreeType, sentry-native, Box3D, meshoptimizer, zstd, VulkanMemoryAllocator, MaskedOcclusionCulling, the KES Editor and the Build Launcher):

```sh
git clone --recursive https://github.com/PandaDex/kes-engine.git
# or, in an existing clone:
git submodule update --init --recursive
```

Prebuilt binaries (the Slang shader compiler, FBX2glTF, the Tracy viewer, Steam Audio) are not in git. Download them once, and again whenever `external/external_version` changes:

```sh
# Windows
powershell -ExecutionPolicy Bypass -File external/download_external.ps1
# Linux
./external/download_external.sh
```

## Build with the Build Launcher

This is the usual way.

1. Build the tools. They are a separate CMake project in `tools/`:

   ```sh
   cmake -S tools -B tools/build
   cmake --build tools/build --config Release
   ```

   `kes-editor`, `kesBuildLauncher` and `kesbuild` end up in `tools/bin`. The editor links the engine, so this step also configures and builds the parts of the engine the editor needs (in `tools/build/kes-editor-engine`).

2. Start `tools/bin/kesBuildLauncher`.
3. Pick a profile, for example **Development**, and build it. The launcher configures and compiles the engine and the game, then starts the game.

Each profile builds into its own folder, `out/build/profile-<name>`. See [Packaging](../guides/packaging.md#build-launcher) for what the profiles contain.

## Build with CMake

The presets in `CMakePresets.json` cover the common configurations:

| Preset | Platform | Notes |
| --- | --- | --- |
| `x64-debug`, `x64-release` | Windows | |
| `x64-profile` | Windows | RelWithDebInfo with Tracy |
| `x86-debug`, `x86-release` | Windows | |
| `gdk-x64-debug`, `gdk-x64-release` | Windows | GDK for PC |
| `linux-debug`, `linux-release` | Linux | |
| `linux-sanitize` | Linux | ASan and UBSan |
| `package-windows`, `package-gdk`, `package-linux` | | Packaging builds. The Build Launcher does the same with less typing. |

```sh
cmake --preset x64-debug
cmake --build out/build/x64-debug --target game
```

Without a preset:

```sh
cmake -S . -B out/build/dev
cmake --build out/build/dev --config Debug --target game
```

Besides the game, the engine build produces `pak-tool`, `dec-gen`, the samples, the tests and, when Qt is found, the KES Editor. All build options are listed in [CMake options](../reference/cmake-options.md).

:::note
With Visual Studio generators, the first build after adding or removing a `.slang` file regenerates the project, and after a removal it can fail once. Build again. Ninja doesn't have this problem.
:::

## Run

The game executable runs from its build folder. Development builds copy the content, the engine assets, the compiled shaders and `config/` next to it on every build, so there is no install step.

```sh
# Visual Studio generators put it in a folder per configuration
out/build/dev/game/Debug/game.exe -windowed -map=maps/startup.mapc
```

[Command-line options](../reference/command-line.md) lists what the engine reads.

## Tests

Unit tests live in `tests/` and need no GPU or window:

```sh
cmake --build out/build/x64-debug --target kes_tests
ctest --test-dir out/build/x64-debug -C Debug --output-on-failure
```

`kes_tests` can also be run directly with part of a test name as a filter (`kes_tests pak`).

`KES_WARNINGS_AS_ERRORS` makes warnings fatal. CI builds with it on Windows and Linux, and runs `linux-sanitize` too.
