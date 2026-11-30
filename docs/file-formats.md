# Asset and File Formats

This document covers the file types currently used by KES.

## Asset Discovery

The editor scans `Project.AssetRoot` recursively and classifies assets by extension.

| Extension   | Purpose                                | Format           |
| ----------- | -------------------------------------- | ---------------- |
| `.kmodel`   | runtime model asset                    | binary           |
| `.ktex`     | runtime texture asset                  | binary           |
| `.kenv`     | baked HDR sky environment              | binary           |
| `.snd`   | runtime sound asset                    | binary           |
| `.kanim`    | runtime animation clip                 | binary           |
| `.ag`       | animation state graph                  | text block       |
| `.mat`      | material graph and material settings   | text block       |
| `.physmat`  | physics material (density, acoustics)  | text block       |
| `.fmap`     | map source, edited in the KES Editor | JSON             |
| `.fmapc`    | compiled map loaded by the engine      | binary (chunked) |
| `.shader`   | shader descriptor                      | text block       |
| `.kproject` | project file                           | text block       |
| `.kdec`     | editor entity/property declarations    | text block       |
| `.pak`      | packaged asset archive                 | binary           |

The conventional asset folders are:

- `meshes/`
- `materials/`
- `textures/`
- `sounds/`
- `maps/`
- `prefabs/`
- `animations/`

The editor does not require those folders for discovery, but it uses them as the default place for newly created/imported assets.

## Shared Text-Block Syntax

Several KES files use the same simple text-block parser.

General shape:

```txt
BlockType
{
    Key = Value
    OtherKey = "Quoted value"
}
```

Rules:

- block headers are `Type {` or `Type` followed by `{` on the next line
- properties are `key = value`
- quoted strings are allowed
- comments start with `#` or `//`
- parsing is line-oriented and intentionally simple

Files using this style include `.kproject`, `.mat`, `.kagraph`, `.shader`, and `.kdec`.

## Project Files: `.kproject`

Project files are text-block files with a single `Project` block.

Current fields:

- `Name`
- `Company`
- `Version`
- `AssetRoot`
- `StartupMap`
- `EntityDefPaths` (editor only)

Example:

```txt
Project
{
    Name = "KES"
    Company = "KES"
    Version = "1.0.0.0"
    AssetRoot = "assets"
    StartupMap = "startup.fmapc"
}
```

`Name`, `Company` and `Version` are baked into the game by `kes_add_game`, like `StartupMap`. `Name` is the window title and the package name, `Name` and `Company` pick the player's data folder (`%APPDATA%\<Company>\<Name>\` on Windows), and `Version` (four numbers) is the build and package version. They default to `kes`, `KES` and `1.0.0.0`; the CMake variables `KES_PROJECT_NAME`, `KES_PROJECT_PUBLISHER` and `KES_PROJECT_VERSION` override them for one build folder.

`AssetRoot` is the root scanned by the editor and used for content-relative paths. Project content uses fixed folders under it: `maps/`, `materials/` and `textures/`. The KES Editor opens the `.kproject` to find them.

`StartupMap` is stored as a project-relative asset path. In practice you should treat it as pointing into the map set under the asset root.

`StartupMap` is also the map the game opens on start: `kes_add_game` reads it and bakes it into the exe (see [Tools and Pipeline](tools-and-pipeline.md)). It names the compiled map relative to the content folder, e.g. `maps/startup.fmapc`. Leave it empty (`StartupMap=""`) to use the engine default `ENGINE_STARTUP_MAP`.

`EntityDefPaths` lists folders with the project's `.dec` entity definitions for the editor, relative to the `.kproject` folder and separated by `;`, e.g. `EntityDefPaths = "editor;tools/entities"`. Missing or empty means `editor`. Folders that don't exist are skipped. Their classes load after the editor's own `entities/` and the user's `user.dec`, so a project can add classes and override engine ones. The engine ignores this key. It can also be edited in the editor's File > Project Settings.

## Maps: `.fmap` and `.fmapc`

Maps are built in the KES Editor (`tools/kes-editor`), a Hammer-style brush editor.

- `.fmap`: the editable source map (JSON). Keep it next to the compiled map; it isn't packaged.
- `.fmapc`: the compiled map the engine loads (`World::LoadMap`, `map_file.h`). Build it with **F9** in the editor or `kes-editor --compile in.fmap out.fmapc`.

`.fmapc` version 3 layout (little-endian): `FORGECMP`, u32 version, u32 flags, then chunks of `{char[4] id, u32 size, data}`. Readers skip unknown chunks, so new data can be added without breaking older engines.

| Chunk  | Contents                                                                                                                                         |
| ------ | ------------------------------------------------------------------------------------------------------------------------------------------------ |
| `MATL` | material paths (content-relative `.mat`, `""` = engine default material)                                                                         |
| `GEOM` | render meshes, one per material per owner: vertices (position, normal, uv) and triangle indices                                                  |
| `ENTS` | entities: class, name, GUID, solid flag, origin, angles, bounds, keyvalues, MapScript links (output, target GUID, input, parameter, delay, once) |
| `BRSH` | convex collision hulls: owner, bounds, planes                                                                                                    |

Data is stored in editor space (Z-up, right-handed, editor units). World geometry is in world space; geometry and brushes owned by an entity are relative to the entity origin. The engine converts on load:

- axes: editor `(x, y, z)` becomes engine `(x, z, y)`; the swap also turns right-handed into left-handed
- units: multiplied by `ENGINE_MAP_UNIT_SCALE` (default `0.0254`, so 1 unit = 1 inch, like Hammer)
- angles: pitch and yaw in degrees become the engine's `Rotation` in radians

How the engine instantiates a map:

- world geometry becomes static scene objects, one per material; world brushes become convex colliders
- entities are created by class name through the entity factory (unknown classes are skipped with a warning)
- keyvalues go to `Entity::ApplyProperty`; the entity name is added to `Tags`
- solid entities also receive `Size` (their bounds) and `ApplyMapGeometry` (meshes and hulls); `BrushEntity` renders and collides with them
- each entity keeps its editor GUID (`Entity::GetGuid`); MapScript links are registered after every entity exists (see [engine-api.md](engine-api.md#mapscript))

The engine's entity classes are declared for the editor in `tools/kes-editor/entities/kes.dec`, generated from the entity headers by `dec-gen` (the `engine_dec` target; see "Editor definitions" in [engine-api.md](engine-api.md#editor-definitions-dec-from-the-headers)). `base.dec` next to it, with the shared base classes (`Targetname`, `Angles`, `EnableDisable`, `Kill`, `RigidBody`, `Occlusion`), is written by hand.

## Shader Descriptor Files: `.shader`

Shader descriptors are text blocks that point to Slang (`.slang`) source files. Shaders are written once and compiled at build time for every enabled renderer (see "Shaders" in `tools-and-pipeline.md`).

Example:

```txt
Shader {
    Name = "Toon"
    Source = "shaders/toon_mesh.slang"
}
```

- `Source` - one `.slang` file that defines both `vsMain` and `psMain`
- `VertexShader` / `PixelShader` - optional per-stage overrides (another `.slang` file)
- a stage that is not provided falls back to the engine's `engine/shaders/mesh_fallback.slang`

The runtime never compiles shaders. It loads the binaries built next to the source path, e.g. `shaders/toon_mesh.vs.spv` (Vulkan) or `shaders/toon_mesh.vs.dxbc` (D3D11). Materials without a `Shader` use the engine's PBR program; see [rendering.md](rendering.md#custom-material-shaders).

## Material Files: `.mat`

`.mat` files are text-block assets that combine:

- material settings for runtime rendering
- a simple authored node graph for the material editor

Current node types:

- `Color`
- `Scalar`
- `Texture`
- `Add`
- `Multiply`
- `Output`

Typical top-level data stored in a material file:

- `Shader` (optional; omitted = the engine's PBR program)
- `BaseTexture`, `BaseColor`
- `Metallic`, `Roughness`, `MetallicRoughnessTexture`
- `NormalTexture`, `NormalScale`
- `OcclusionTexture`, `OcclusionStrength`
- `Emissive`, `EmissiveTexture`, `EmissiveIntensity`
- `AlphaCutoff`
- `Lit`
- `Transparent`
- `DoubleSided`
- `CastShadows`
- `PhysicsMaterial`: a `.physmat` (see below); empty = the default physics material

The keys and their defaults are described in [rendering.md](rendering.md#materials-metallic--roughness-pbr).

- `Node` blocks
- `Link` blocks

Example:

```txt
Material {
    BaseColor = "0.85,0.35,0.25,1"
    Metallic = 0
    Roughness = 0.5
    Lit = true
}

Node {
    Id = 1
    Type = "Color"
    Position = "40,40"
    Value = "0.85,0.35,0.25,1"
}

Link {
    FromNode = 1
    FromSlot = 0
    ToNode = 2
    ToSlot = 0
}
```

## Physics Material Files: `.physmat`

How a surface behaves physically. A material points at one with `PhysicsMaterial = "physics/brick.physmat"`, so every surface with that material shares it. The acoustic values are Steam Audio's material values, in three frequency bands (about 400 Hz, 2.5 kHz and 15 kHz). The spatial audio uses them for the level's surfaces: absorption and scattering shape reflections, transmission sets how much sound gets through a wall (see `AudioSystem` in [engine-api.md](engine-api.md#spatial-audio-steam-audio)).

```txt
PhysicsMaterial {
    Density = 1900
    Absorption = "0.03,0.04,0.07"
    Scattering = 0.05
    Transmission = "0.015,0.015,0.015"
}
```

| Key | Meaning | Default |
|---|---|---|
| `Density` | kg/m3 | 1000 |
| `Absorption` | share of sound energy absorbed on reflection, 0-1, low,mid,high | `0.1,0.2,0.3` |
| `Scattering` | share of reflected sound scattered diffusely, 0-1 | 0.05 |
| `Transmission` | share of sound passing through the surface, 0-1, low,mid,high | `0.1,0.05,0.03` |

Missing keys keep their default; values out of range are clamped. The defaults are Steam Audio's generic material, used for materials without a physics material and for files that fail to load. `engine/physics_material.h` has Steam Audio's presets (generic, brick, concrete, ceramic, gravel, carpet, glass, plaster, wood, metal, rock) with typical densities. The editor opens `.physmat` files in a Physics Material tab with those presets; New > Physics Material creates one under `physics/`, and the material panel picks one for a material.

`AssetSystem::LoadMaterial` loads a material's physics material too: `AssetSystem::GetMaterialPhysics(material)` returns it, or the defaults.

## Animation Graph Files: `.kagraph`

`.kagraph` files are text-block assets representing a small animation state machine.

They store:

- graph metadata such as `Name`, `Model`, and `EntryState`
- parameters
- states
- transitions
- transition conditions

Current parameter types:

- `Bool`
- `Float`
- `Trigger`

Current condition types:

- `BoolTrue`
- `BoolFalse`
- `FloatGreater`
- `FloatLess`
- `Triggered`

Each state references a `.kanim` clip by asset path.

This is the older format. New graphs are `.ag` files (below), which do the same with blending.

## Animation Blend Trees: `.ag`

Text-block files written by the KES Editor's Animation Graph tab and run by `AnimBlendTreeInstance`
(`engine/anim_blend_tree.h`, which also holds the node catalogue). One `AnimBlendTree` header, then
`Node` and `Link` blocks for a node graph that ends in an `Output` node.

A `StateMachine` node adds `State` and `Transition` blocks. Each state has its own graph: nodes with
`Graph = <state id>` belong to that state, and the state's `Output` node gives its pose. Nodes
without `Graph` are in the top-level graph. Links only join nodes of the same graph.

```txt
Node {
    Id = 1
    Type = "StateMachine"
    Name = "Locomotion"
}

State {
    Id = 1
    Machine = 1
    Name = "Idle"
    Entry = true
}

Node {
    Id = 3
    Graph = 1
    Type = "Output"
}

Transition {
    Machine = 1
    From = 1          # or "Any" for Any State
    To = 2
    Duration = 0.2    # cross-fade seconds
    ExitTime = 0.9    # optional: wait until the state's main clip is this far (0..1)
    Condition = "Speed Greater 0.1"
    Condition = "Jump Triggered"
}
```

- Transitions are checked in file order and at most one fires per frame. All conditions must pass;
  a transition with no conditions and no exit time never fires.
- Condition ops: `IsTrue`, `IsFalse`, `Greater`, `Less`, `GreaterEqual`, `LessEqual`, `Equal`,
  `NotEqual`, `Triggered`. Parameter names can't contain spaces.
- Parameters used by conditions need no parameter node. A `Triggered` parameter is a trigger: game code
  sets it with `SkinnedModelEntity::SetAnimTrigger` and it stays set until a transition using it fires.
- Entering a state restarts its clips and nested state machines. A transition that interrupts a
  cross-fade blends from the last pose.
- A state machine can't be nested inside one of its own states.

## Particle System Files: `.kfx`

Text-block files written by the KES Editor's Particle System tab:

```txt
System
{
    Version = 1
    Warmup = 0
}

Emitter
{
    Name = "Sparks"
    MaxParticles = 400
    Duration = 0
    Loop = true
}

Module
{
    Emitter = 0
    Stage = ParticleUpdate
    Type = ScaleColor
    Enabled = true
    Param.Scale = "gradient NormalizedAge ; 0 1 1 1 1 ; 1 1 1 1 0"
}

Renderer
{
    Emitter = 0
    Type = Light
    Param.Radius = "curve NormalizedAge 2 ; 0 1 ; 1 0.3"
}
```

`UserParam`, `Graph`, `GraphNode` and `GraphLink` blocks complete the format. Modules, values and graphs are described in [particles.md](particles.md).

## Editor Declaration Files: `.kdec`

`.kdec` files are editor-only declaration assets used by the map editor to describe:

- available entity classes
- property definitions
- enum choices
- display metadata such as labels, descriptions, and colors

This is similar in purpose to an FGD-style declaration file.

## Model Files: `.kmodel`

`.kmodel` is the runtime model format.

Container info:

- magic: `KMDL`
- version: `1`
- format type: binary

Stored data:

- `sourcePath`
- material table
- mesh list
- node hierarchy
- bone list

Each mesh stores:

- vertices
- indices
- primitives

Each vertex currently stores:

- position
- normal
- tangent
- UV
- vertex color
- up to 4 bone indices
- up to 4 bone weights

The format is glTF-like in structure: meshes, nodes, materials, and skinning data are all part of the same asset.

### Material slots

The material table is a list of slots, each with a name and an optional `.mat` path. Every primitive names one slot (or `-1`, none), so one mesh can use several materials and each mesh (body) of a model can have its own. The importer makes one slot per source material a primitive uses: glTF/FBX material names, OBJ `usemtl` names. The model editor assigns `.mat` files to slots, adds slots and picks the slot of each mesh part.

A part's material, first match wins:

1. the entity key `Material.<slot name>` (the KES Editor lists one field per slot under _Material slots_)
2. the slot's `.mat` in the `.kmodel`
3. the entity `Material`
4. the model's default material
5. the engine default (white)

A child model uses its slot materials, then the child's `materialPath`, then its own default material; the parent entity's keys don't reach it. Re-importing keeps slot materials by slot name, and keeps the slot picked in the model editor for a part the new source leaves without a material.

Game code can change a slot at runtime with `SkinnedModelEntity::SetSlotMaterialPath(slot, path)` (an empty path removes the override).

## Texture Files: `.ktex`

`.ktex` is the texture format: the cooked GPU data plus, in the editor, the texture's settings and its original image. Reader, writer and cooker are shared by the engine, the importer and the KES Editor (`engine/texture_format.h`, `engine/texture_cook.h`).

Container info:

- magic: `KTEX`
- version: `2` (version `1` files still load, see below)
- format type: binary, little endian

Stored data, in order:

- `sourcePath`: the original file name
- `width`, `height`: mip 0 after cooking
- `format`: `1` RGBA8, `2` BC1, `4` BC4, `5` BC5, `6` BC7
- `flags`: sRGB, clamp / mirror U and V, point filtered, no anisotropy, no mip filter, normal map
- `mipCount`
- pixel bytes: every mip, mip 0 first, tightly packed. BC mips take whole 4x4 blocks, so 2x2 and 1x1 mips are one block.
- settings: text, `Group=<name>` plus the overridden keys of the table below
- source image: the original file's bytes. Editor only: packaging strips it (`pak-tool --strip-texture-sources`).

Version 1 files hold RGBA8 mip 0 only. The renderers make their mips at load and take the color space from the material slot, as before. Opening one in the Texture Editor cooks it, and saving writes version 2 with the old pixels as a PNG source.

### Texture groups and settings

As in UE, every texture belongs to a group, and each setting comes from the group unless the texture overrides it. The Texture Editor (double-click a `.ktex` in the Asset Browser) shows the group, the values in effect, and an override check box per setting. Every change re-cooks in the background so the preview shows the compressed result. Save writes the file.

| Key | Values | |
|---|---|---|
| `Compression` | `Default` (BC7), `DefaultSmall` (BC1), `NormalMap` (BC5), `Masks` (BC7, linear), `Grayscale` (BC4), `UserInterface` (RGBA8), `Uncompressed` (RGBA8) | `NormalMap`, `Masks` and `Grayscale` are never sRGB |
| `SRGB` | `True`, `False` | |
| `MipGen` | `Box`, `NoMipmaps` | box filter in linear space; normal map mips are renormalized |
| `MaxSize` | `0` (no limit), or the largest side | the top mips are dropped until it fits |
| `LODBias` | `0` and up | top mips dropped when cooking |
| `Filter` | `Default` (anisotropic), `Nearest`, `Bilinear`, `Trilinear` | |
| `AddressU`, `AddressV` | `Wrap`, `Clamp`, `Mirror` | shown as Address X / Y in the editor |

Built-in groups:

| Group | Compression | sRGB | Other |
|---|---|---|---|
| `World` | Default (BC7) | yes | |
| `WorldNormalMap` | NormalMap (BC5) | no | |
| `WorldMasks` | Masks (BC7) | no | metallic / roughness / occlusion packs |
| `Grayscale` | Grayscale (BC4) | no | |
| `Effects` | Default (BC7) | yes | |
| `UI` | UserInterface (RGBA8) | yes | no mipmaps, bilinear, clamp |
| `Pixel` | Uncompressed (RGBA8) | yes | no mipmaps, nearest |

A project changes groups or adds its own in `config/TextureGroups.ini` next to the `.kproject`, with the keys above:

```ini
[Group.World]
MaxSize=2048

[Group.Terrain]
Compression=DefaultSmall
SRGB=True
LODBias=1
```

The importer picks a new texture's group from its name: `_n`, `_nrm`, `_normal` -> `WorldNormalMap`; `_orm`, `_arm`, `_mr`, `_rough`, `_ao`, `_mask`, `_metal` -> `WorldMasks`; a `ui/` folder -> `UI`; anything else `World`. `model-importer --group=<name>` sets it. A re-import keeps the texture's settings.

Normal maps store X and Y only (BC5); shaders rebuild Z with `KesUnpackNormal`, which reads RGBA8 normal maps the same way. Compression is Compressonator's CMP_Core (`external/compressonator`). A Vulkan device without BC support gets the textures decoded to RGBA8 at load.

## Environment Files: `.kenv`

`.kenv` is an HDR sky, baked by the importer from an equirectangular `.hdr`: the middle of the image faces +Z, +X is to its right, and the top row is straight up. Reader and writer: `engine/environment_file.h`; baker and `.hdr` decoder: `engine/environment_bake.h`.

It holds:

- **Sky cube**, for the background: BC6H (unsigned) by default, RGBA16F with `--uncompressed-sky`. The face is the image width / 4, rounded down to a power of two and capped at 2048 (`--sky-size=N`), with a full mip chain.
- **Reflection cube**: 128 pixels, 6 RGBA16F mips, GGX-prefiltered for roughness `mip / 5`, using filtered importance sampling (each sample reads the source mip that matches its solid angle, so a bright sun doesn't leave fireflies).
- **SH9 irradiance** (/ pi, cosine-convolved), the same terms as the gradient sky.
- The source `.hdr` (editor only). `pak-tool --strip-texture-sources` removes it from packaged builds, as it does for `.ktex`.

Cube faces are stored +X -X +Y -Y +Z -Z, each with its mips largest first. A `.kenv` whose reflection cube doesn't match the engine's (128, 6 mips) is ignored with a log message; re-import it.

## Sound Files: `.snd`

`.snd` is the runtime sound format.

Container info:

- magic: `KSND`
- version: `2` (version `1` files still load: float PCM, no encoding field)
- format type: binary

Stored data:

- `sourcePath`
- `sampleRate`
- `channels`
- `frameCount`
- `encoding`: `0` = float32 PCM, `1` = QOA
- payload count: samples for PCM, bytes for QOA
- payload: interleaved `float32` PCM samples, or a complete QOA stream ([Quite OK Audio](https://qoaformat.org), `external/qoa`)

Notes:

- only mono and stereo are currently supported
- the importer decodes the source (`.wav`, `.mp3`, `.ogg`) and writes QOA by default (about 3.2 bits per sample, near-transparent); `model-importer --pcm` keeps float PCM
- QOA frames are self-contained (5120 samples each), so long sounds are decoded while they play (`AudioSystem`)

## Animation Clip Files: `.kanim`

`.kanim` is the runtime animation clip format.

Container info:

- magic: `ANIM`
- version: `1`
- format type: binary

Stored data:

- `name`
- `sourcePath`
- `modelPath`
- `duration`
- `looping`
- track list

Each track targets a node and stores:

- translation keys
- rotation keys
- scale keys

This format is separate from `.kmodel`; models and clips are linked by path and node names/indexes.

## Translation Files: `.po`

GNU gettext PO files, one per language, in `content/localization/<code>.po`
(`en.po`, `pl.po`, `pt_BR.po`). UTF-8 only. Each entry's `msgid` is its key
(`MainMenu.NewGame`, referenced as `#MainMenu.NewGame`) and `msgstr` the text
in that file's language. Plural forms come from the header's
`Plural-Forms`. See [Localization](localization.md).

## Pak Files: `.pak`

`.pak` is the packaged content archive used by the runtime.

Container info:

- magic: `KPAK`
- index magic: `INDX`
- version: `1`
- format type: binary archive

Behavior:

- stores asset files with their normalized content-relative paths
- mounts multiple pak files from the content directory
- later pak mounts can override earlier entries by path
- supports optional encryption

Current encryption details:

- encryption is optional
- encrypted and unencrypted pak files are both supported
- the key is a 32-byte key represented as 64 hex characters
- the runtime key comes from `ENGINE_PAK_ENCRYPTION_KEY_HEX` or an override
- the current implementation uses a ChaCha20-style stream cipher
- encryption is not authenticated signing

## Source Import Formats

The importer currently converts common source formats into runtime formats:

| Source                                           | Imported Runtime Asset |
| ------------------------------------------------ | ---------------------- |
| `.obj`, `.gltf`, `.glb`, `.fbx`                  | `.kmodel`              |
| `.png`, `.jpg`, `.jpeg`, `.bmp`, `.tif`, `.tiff` | `.ktex`                |
| `.hdr` (Radiance RGBE)                           | `.kenv`                |
| `.wav`, `.mp3`, `.ogg`                           | `.snd`              |

## Format Stability

These file formats are engine-private formats, not a stable public specification yet. Version fields exist in the binary containers, but schema changes should still be treated as likely while the engine is under active development.
