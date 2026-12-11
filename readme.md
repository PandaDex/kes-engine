# KES Engine

[![CI](https://github.com/PandaDex/kes-engine/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/PandaDex/kes-engine/actions/workflows/ci.yml) <br/>
`⚠️ The engine is slowly entering the beta stage. API will be more stable without often breaking changes, but things still can be broken. Use with caution; production use not recommended.` <br/>
Lightweight modern game engine built with C++ 20, SDL3 and Vulkan or DirectX 11. Runs on Windows (including support for GDK  PC) and Linux.
<br />
Documentation is located in the `docs` directory, start with `docs/index.md`. The pages are Markdown for a Starlight site.

### Features

**Rendering** (`docs/guides/rendering.md`)

- Per-pixel PBR, HDR, sky ambient / IBL
- Clustered point and spot lights (up to 4096), up to 4 directional lights
- Cascaded shadows and a cached local shadow atlas
- Clustered decals
- Occlusion culling (CPU masked occlusion, skinned bounds)
- LODs (authored `_LOD<n>` meshes or generated with meshoptimizer)
- Texture compression (BC formats, UE-style texture groups)
- Multi-material slots per model
- Fog
- Post processing: bloom, auto exposure, vignette, color grading, tonemappers, CAS sharpening, SSAO, contact shadows, SSR, depth of field, motion blur, post-process volumes
- Anti-aliasing: MSAA, FXAA, CMAA2, TAA
- Particle system with particle lights (`.kfx`, `docs/guides/particles.md`)

**Gameplay & runtime**

- Entity system with editor-visible properties (`.dec` generated from header markup)
- MapScript: entity inputs/outputs linked in the editor
- Physics: rigid bodies, character mover, ray casts, physics materials
- Animation system with animation graphs and state machines
- Audio with Steam Audio spatialization (HRTF, occlusion, reflections driven by physics materials)
- Input handling with input maps
- UI system (HTML/CSS via RmlUi: `.rml` documents, `.rcss` style sheets, data binding, no scripting; showcase sample in `samples/ui`, see `docs/guides/ui.md`)
- Localization (key-based `.po` files, `docs/guides/localization.md`)
- Asset system with loose files or `.pak` archives (zstd compression, optional encryption, small patches, DLC paks)
- Crash reporting (Crashpad minidumps, optional upload with player consent; see `docs/guides/crash-reporting.md`)
- Profiling with Tracy (`docs/guides/profiling.md`)

**Tools**

- KES Editor: Hammer-style brush level editor and the editor for every asset type
- Model importer: Assets importer, imports commonly used files to engine. Models, Textures, Sounds, HDR Env
- Build Launcher (GUI + `kesbuild` CLI) with shareable build profiles in `build-profiles/`

# Building

## Requirements

- CMake 3.21+
- Windows: Visual Studio 2022 or newer (MSVC), Vulkan SDK 1.4.350
- Linux: GCC with C++ 20, Ninja, Vulkan headers/loader (`libvulkan-dev`), SDL 3.4.16 built and installed (pass its location with `-DCMAKE_PREFIX_PATH`)
- Qt 6.4+ for the KES Editor and Build Launcher.

## Submodules

Tracy, RmlUi, FreeType, sentry-native, Box3D, meshoptimizer, zstd, VulkanMemoryAllocator, MaskedOcclusionCulling, the KES Editor and the Build Launcher are git submodules. Clone with `--recursive`, or fetch them afterwards: <br/>
`git submodule update --init --recursive` <br/>

## External binaries

Prebuilt tools and libraries (Slang shader compiler, FBX2glTF, Tracy viewer, Steam Audio libraries) are not stored in git. Download them once (and again whenever `external/external_version` changes): <br/>
Windows: `powershell -ExecutionPolicy Bypass -File external/download_external.ps1` <br/>
Linux: `./external/download_external.sh` <br/>
To publish new binaries, upload `external.zip` to a release tagged `external-v<N>` and put `<N>` in `external/external_version`.

## Build steps

1. Build the tools first. They are a separate CMake project in `tools/` and need Qt 6: <br/>
   `cmake -S tools -B tools/build` <br/>
   `cmake --build tools/build --config Release` <br/>
   The executables (`kes-editor`, `kesBuildLauncher`, `kesbuild`) end up in `tools/bin`. The editor links the engine, so this step also configures the engine (in `tools/build/kes-editor-engine`) and builds only what the editor needs.
2. Start `tools/bin/kesBuildLauncher`.
3. Pick a build profile and build it. This configures and compiles the engine and the game.

The engine build also produces the KES Editor (when Qt 6 is found), `pak-tool`, `dec-gen`, the samples and the tests. See `docs/guides/editor.md` and `docs/guides/packaging.md` for more on the tools.

## CMake presets

The launcher profiles cover the usual configurations. The presets are there for building straight from CMake or an IDE:

| Preset                                            | Platform | Notes                         |
| ------------------------------------------------- | -------- | ----------------------------- |
| `x64-debug`, `x64-release`                        | Windows  |                               |
| `x64-profile`                                     | Windows  | RelWithDebInfo with Tracy     |
| `x86-debug`, `x86-release`                        | Windows  |                               |
| `gdk-x64-debug`, `gdk-x64-release`                | Windows  | GDK for PC                    |
| `linux-debug`, `linux-release`                    | Linux    |                               |
| `linux-sanitize`                                  | Linux    | ASan + UBSan                  |
| `package-windows`, `package-gdk`, `package-linux` |          | Run packaging scenarios (not recommended); use the build launcher instead. |

## Tests

Unit tests are in `tests/` and don't need a GPU or a window. Build the `kes_tests` target, then run `ctest --test-dir <build folder> -C Debug --output-on-failure`, or run `kes_tests` directly with part of a test name to filter (`kes_tests pak`). <br/>
`KES_WARNINGS_AS_ERRORS` makes warnings fatal, and `KES_SANITIZE` (or the `linux-sanitize` preset) enables ASan and UBSan. CI runs both on Linux, and warnings as errors on Windows.

# License

MIT, see `LICENSE.txt`. Third-party notices are in `external/thirdpartylegalnotices.txt`.
