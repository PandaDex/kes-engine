---
title: File formats
description: What every KES file holds, with versions, magic numbers and text keys.
sidebar:
  order: 1
---

These formats are engine-private and still change. Binary containers carry a version, and readers reject versions they don't know, usually with a message to re-import or rebuild.

Binary files are little-endian.

## Text block syntax

`.kproject`, `.mat`, `.physmat`, `.sndclass`, `.shader`, `.ag` and `.kfx` share one simple format:

```txt
BlockType
{
    Key = Value
    OtherKey = "Quoted value"
}
```

- A block header is `Type {`, or `Type` with `{` on the next line.
- Properties are `Key = Value`. Quotes are optional unless the value has spaces.
- Comments start with `#` or `//`.
- Parsing is line-based.

## Overview

| Extension | Format | Contents |
| --- | --- | --- |
| `.kproject` | text block | project settings |
| `.map` | JSON | editor map source |
| `.mapc` | binary, chunked | compiled map |
| `.mdl` | binary | model |
| `.anim` | binary | animation clip |
| `.ag` | text block | animation graph |
| `.kagraph` | text block | older animation state machine |
| `.tex` | binary | texture |
| `.env` | binary | HDR environment |
| `.mat` | text block | material |
| `.physmat` | text block | physics material |
| `.shader` | text block | shader descriptor |
| `.slang` | Slang source | shader code |
| `.slangnodes` | | Shader Graph source, editor only |
| `.snd` | binary | sound |
| `.sndclass` | text block | sound class |
| `.kfx` | text block | particle system |
| `.imap` | JSON-like | input map |
| `.po` | GNU gettext | translations |
| `.rml`, `.rcss` | RmlUi | UI documents and style sheets |
| `.dec` | FGD-like | editor entity definitions |
| `.pak` | binary | content archive |

## .kproject

One `Project` block. See [Project layout](../getting-started/project-layout.md#the-project-file) for the keys.

```txt
Project {
    Name="KES"
    Company="KES"
    Version="1.0.0.0"
    AssetRoot="content"
    StartupMap="maps/startup.mapc"
    EntityDefPaths="editor"
}
```

## .map and .mapc

`.map` is the editor's JSON source. It stays next to the compiled map and isn't packaged.

`.mapc` is what the engine loads. Header: `FORGECMP` (8 bytes), u32 version (3), u32 flags. Then chunks of `{ char[4] id, u32 size, data }`. Readers skip unknown chunks.

| Chunk | Contents |
| --- | --- |
| `MATL` | material paths (content-relative `.mat`; empty = engine default) |
| `GEOM` | render meshes, one per material per owner: positions, normals, UVs, indices |
| `ENTS` | entities: class, name, GUID, solid flag, origin, angles, bounds, key/values, MapScript links (output, target GUID, input, parameter, delay, once) |
| `BRSH` | convex collision hulls: owner, bounds, planes |

Data is in editor space: Z up, right-handed, editor units. World geometry is in world space; an entity's geometry is relative to its origin. The engine converts on load: `(x, y, z)` becomes `(x, z, y)` (which also flips handedness), lengths are multiplied by `ENGINE_MAP_UNIT_SCALE` (0.0254), and angles in degrees become radians.

## .mdl

Magic `KMDL`, version 5.

| Version | Added |
| --- | --- |
| 2 | sockets and colliders |
| 3 | default material and child models |
| 4 | child animations |
| 5 | LODs |

Contents: source path, material slots (name and optional `.mat`), default material, meshes, node hierarchy, bones, sockets, colliders, child models, LOD levels.

Each mesh has vertices, indices and primitives. A primitive is a range of indices and the material slot it uses (-1 = none). Vertices hold position, normal, tangent, UV, colour, and up to 4 bone indices and weights. Mesh LODs are extra index ranges over the same vertices.

## .anim

Magic `ANIM`, version 1. Name, source path, model path, duration, looping flag, and one track per animated node with translation, rotation and scale keys. Clips refer to the model's nodes by name and index.

## .ag

Written by the Animation Graph tab. An `AnimBlendTree` header, then `Node` and `Link` blocks forming a graph that ends in an `Output` node.

A `StateMachine` node adds `State` and `Transition` blocks. Nodes with `Graph = <state id>` belong to that state's graph:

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
    From = 1          # or "Any"
    To = 2
    Duration = 0.2    # cross-fade seconds
    ExitTime = 0.9    # optional, 0-1 of the state's main clip
    Condition = "Speed Greater 0.1"
    Condition = "Jump Triggered"
}
```

Links only join nodes of the same graph. A state machine can't be nested inside one of its own states.

## .tex

Magic `KTEX`, version 2.

| Field | |
| --- | --- |
| source path | original file name |
| width, height | of mip 0 after cooking |
| format | 1 RGBA8, 2 BC1, 4 BC4, 5 BC5, 6 BC7 |
| flags | sRGB, clamp/mirror U and V, point filtered, no anisotropy, no mip filter, normal map |
| mip count | |
| pixels | every mip, largest first, tightly packed. BC mips use whole 4×4 blocks. |
| settings | text: `Group=<name>` and the overridden settings |
| source image | the original file's bytes. Editor only; packaging strips it. |

Version 1 files (RGBA8 mip 0 only) still load. Opening one in the Texture tab and saving converts it.

## .env

Magic `KENV`, version 1. Baked from an equirectangular `.hdr`: the middle of the image faces +Z, +X is to its right, the top row is straight up.

- **Sky cube**: BC6H, or RGBA16F when imported uncompressed. Face size is the image width / 4, rounded down to a power of two, at most 2048 by default. Full mip chain.
- **Reflection cube**: 128 px, 6 RGBA16F mips, GGX-prefiltered for roughness `mip / 5`.
- **SH9 irradiance**.
- **Source `.hdr`**: editor only, stripped by packaging.

Cube faces are stored +X −X +Y −Y +Z −Z, each with its mips largest first. A file whose reflection cube doesn't match the engine's (128 px, 6 mips) is ignored with a log message; re-import it.

## .mat

A `Material` block, optionally followed by `Node` and `Link` blocks for the material editor:

```txt
Material {
    BaseColor = "0.85,0.35,0.25,1"
    BaseTexture = "textures/brick.tex"
    Metallic = 0
    Roughness = 0.5
    Shader = "shaders/brick.shader"
    PhysicsMaterial = "physics/brick.physmat"
}
```

Keys and defaults are listed in [Rendering](../guides/rendering.md#materials).

## .physmat

```txt
PhysicsMaterial {
    Density = 1900
    Absorption = "0.03,0.04,0.07"
    Scattering = 0.05
    Transmission = "0.015,0.015,0.015"
}
```

Keys and defaults are in [Assets](../guides/assets.md#physics-materials). Missing keys keep their defaults and values out of range are clamped.

## .shader

```txt
Shader {
    Name = "Toon"
    Source = "shaders/toon.slang"
}
```

`VertexShader` and `PixelShader` override one stage. The runtime loads the compiled binaries next to the source: `toon.vs.spv`, `toon.ps.spv` (Vulkan) and `toon.vs.dxbc`, `toon.ps.dxbc` (D3D11).

## .snd

Magic `KSND`, version 3. Source path, sample rate, channel count (1 or 2), frame count, encoding (0 = float32 PCM, 1 = QOA), sound class path, payload size, then the payload: interleaved float samples or a complete [QOA](https://qoaformat.org) stream. QOA frames are self-contained (5120 samples), which is what allows decoding while playing. Version 1 files (float PCM, no encoding field) and version 2 files (no sound class) still load. Sounds without a class are still written as version 2.

## .sndclass

```txt
SoundClass {
    Parent = "sounds/master.sndclass"
    Bus = "Effects"
    Volume = 0.8
    Pitch = 1
    LowPassFrequency = 20000
    DistanceScale = 1
    PlayWhilePaused = 0
    AlwaysPlay = 0
    Occlusion = 1
    Reflections = 1
}
```

Keys and how they combine are in [Audio](../guides/audio.md#sound-classes). Without `Bus` the class inherits it.

## .kfx

Written by the Particle System tab:

```txt
System {
    Version = 1
    Warmup = 0
}

Emitter {
    Name = "Sparks"
    MaxParticles = 400
    Duration = 0
    Loop = true
}

Module {
    Emitter = 0
    Stage = ParticleUpdate
    Type = ScaleColor
    Enabled = true
    Param.Scale = "gradient NormalizedAge ; 0 1 1 1 1 ; 1 1 1 1 0"
}

Renderer {
    Emitter = 0
    Type = Light
    Param.Radius = "curve NormalizedAge 2 ; 0 1 ; 1 0.3"
}
```

`UserParam`, `Graph`, `GraphNode` and `GraphLink` blocks complete it. Modules, renderers and graphs refer to their emitter by index. Values are written as `const 1 2 3`, `random uniform 0 0 ; 1 1`, `curve <input> <scale> ; t v ; ...`, `gradient <input> ; t r g b a ; ...` or `graph <index>`.

## .imap

The input map. One entry per action, see [Input](../guides/input.md#the-input-map).

## .po

GNU gettext, UTF-8 only, one file per language in `content/localization/`. `msgid` is the key, `msgstr` the text. See [Localization](../guides/localization.md).

## .dec

Editor entity definitions, similar to Hammer's FGD:

```txt
@PointClass base(Targetname, Angles) color(255 0 200) size(-12 -12 -12, 12 12 12)
    = my_turret : "A turret."
[
    damage(integer) : "Damage" : 25
    target(target_destination) : "Target"
    input  Activate(void)
    output OnFire(void)
]
```

Generate them from C++ headers instead of writing them, see [Editor definitions](../guides/entities.md#editor-definitions). `tools/kes-editor/entities/base.dec` documents the full syntax.

## .pak

A pak is `<name>_master.pak` plus data archives `<name>_000.pak`, `<name>_001.pak`, ... The name sets the tier; see [Packaging](../guides/packaging.md#paks). All values are little endian.

`<name>_master.pak`:

| Field | Type |
| --- | --- |
| magic | `KPAK` |
| version | u32, 3 |
| flags | u32, bit 0 = encrypted |
| tier | u32: 0 engine, 1 base, 2 dlc, 3 patch; must match the name |
| archive count | u32 |
| file count | u32 |
| archive table offset | u64 |
| index offset | u64 |
| index size | u64 |
| nonce | 12 bytes, for the index and inline files |
| reserved | u32 |

The 64-byte header is followed by inline files, the archive table and the index.

Archive table, one 24-byte record per archive: u64 size, u32 CRC-32 of the stored bytes, 12-byte nonce. The engine checks every archive's size when it mounts.

Index: `INDX`, u32 file count, then per file: u32 length + path (content-relative, lower case), u32 CRC-32 of the uncompressed data, u16 archive (`0xFFFF` = inline in the master), u8 codec (0 stored, 1 zstd), u64 offset, u64 stored size, u64 size.

Archives hold the stored bytes of each file with no header. A file is zstd-compressed when that saves at least 1/16 of it, then encrypted if the pak is. Optional encryption uses a ChaCha20-style stream cipher with a 32-byte key, keyed per file by its nonce and the byte offset; it isn't authenticated.
