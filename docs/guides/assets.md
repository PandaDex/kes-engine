---
title: Assets
description: Asset types, how the engine finds them, texture groups, model material slots and LODs.
sidebar:
  order: 4
---

## Asset types

| Extension | What it is | Made by |
| --- | --- | --- |
| `.mapc` | compiled map | editor, F9 |
| `.mdl` | model: meshes, materials slots, skeleton, sockets, colliders, LODs | import |
| `.anim` | animation clip | import, from glTF/FBX |
| `.ag` | animation graph (blend tree, state machines) | Animation Graph tab |
| `.tex` | texture, cooked for the GPU | import |
| `.env` | HDR sky with baked lighting | import, from `.hdr` |
| `.mat` | material | editor, or by hand |
| `.physmat` | physics material: density and acoustics | editor, or by hand |
| `.shader` | points a material at a Slang shader | editor, or by hand |
| `.snd` | sound | import |
| `.sndclass` | sound class: shared volume, pitch, filter and bus for a group of sounds | editor, or by hand |
| `.kfx` | particle system | Particle System tab |
| `.rml`, `.rcss` | UI document and style sheet | by hand |
| `.po` | translations, one per language | Localization tab, or any PO editor |
| `.pak` | archive of all of the above | packaging |

Byte layouts and text keys are in [File formats](../reference/file-formats.md).

## Paths

Every asset is loaded by a path relative to the content root: `meshes/crate.mdl`, `sounds/door.snd`. Use forward slashes. The content root is `content/` next to the executable (`ENGINE_CONTENT_DIRECTORY`).

To run against another folder, pass `-assetpath <path>` (also `--assetpath=<path>`). This is handy for pointing a build at the source content folder while iterating.

## Loose files and paks

The engine reads loose files first, then paks. Every `*_master.pak` in the content folder is mounted at startup, and a path in a higher tier (patch, dlc, base, engine) wins. See [Paks](packaging.md#paks).

Development builds use loose files: `kes_add_game` copies the content next to the executable on every build. Packaged builds put game content in the `base` pak, each `content/dlc/<name>/` folder in a `dlc_<name>` pak, and engine assets in the `engine` pak. See [Packaging](packaging.md).

## Loading from code

Most assets are loaded for you by the entities that use them. When you need one yourself, go through `AssetSystem`:

```cpp
AssetSystem& assets = *game->assets;
ModelHandle model = assets.LoadModel("meshes/crate.mdl");
MaterialHandle wood = assets.LoadMaterial("materials/wood.mat");

if (const KModelData* data = assets.GetModel(model))
    GameLogf("%zu meshes", data->meshes.size());
```

Loads are cached by path. A file that fails to load is logged once and returns handle 0 until `Clear()`, so calling `Load*` again is cheap. Sounds are loaded by `AudioSystem` and particle systems by `ParticleWorld`, not here. See [AssetSystem](../api/asset-system.md).

## Textures

Textures are imported to `.tex`: the cooked GPU data, the texture's settings and, in the editor, the original image. Packaging strips the original (`pak-tool --strip-texture-sources`).

### Texture groups

Every texture belongs to a group, and each setting comes from the group unless the texture overrides it. Open a `.tex` in the Texture tab to change its group or override a setting. Every change re-cooks in the background so the preview shows the compressed result.

| Group | Compression | sRGB | Other |
| --- | --- | --- | --- |
| `World` | BC7 | yes | |
| `WorldNormalMap` | BC5 | no | |
| `WorldMasks` | BC7 | no | metallic / roughness / occlusion packs |
| `Grayscale` | BC4 | no | |
| `Effects` | BC7 | yes | |
| `UI` | RGBA8 | yes | no mipmaps, bilinear, clamp |
| `Pixel` | RGBA8 | yes | no mipmaps, nearest |

The importer picks the group from the file name:

| Name contains | Group |
| --- | --- |
| `_n`, `_nrm`, `_normal` | `WorldNormalMap` |
| `_orm`, `_arm`, `_mr`, `_rough`, `_ao`, `_mask`, `_metal` | `WorldMasks` |
| in a `ui/` folder | `UI` |
| anything else | `World` |

Settings:

| Key | Values |
| --- | --- |
| `Compression` | `Default` (BC7), `DefaultSmall` (BC1), `NormalMap` (BC5), `Masks` (BC7, linear), `Grayscale` (BC4), `UserInterface` (RGBA8), `Uncompressed` (RGBA8) |
| `SRGB` | `True`, `False`. `NormalMap`, `Masks` and `Grayscale` are never sRGB. |
| `MipGen` | `Box`, `NoMipmaps` |
| `MaxSize` | `0` (no limit) or the largest side in pixels |
| `LODBias` | number of top mips dropped when cooking |
| `Filter` | `Default` (anisotropic), `Nearest`, `Bilinear`, `Trilinear` |
| `AddressU`, `AddressV` | `Wrap`, `Clamp`, `Mirror` |

A project changes built-in groups or adds its own in `config/TextureGroups.ini`:

```ini
[Group.World]
MaxSize=2048

[Group.Terrain]
Compression=DefaultSmall
SRGB=True
LODBias=1
```

Normal maps store only X and Y (BC5). Shaders rebuild Z with `KesUnpackNormal`. On a Vulkan device without BC support, textures are decoded to RGBA8 at load.

## Models

`.mdl` holds the meshes, a skeleton, material slots, sockets, colliders, child models and LODs. The Model tab edits everything except the geometry.

### Material slots

A model has a list of named material slots, one per source material. Each mesh part uses one slot. A part's material is the first of these that is set:

1. the entity key `Material.<slot name>` (the editor shows one field per slot)
2. the slot's `.mat` saved in the `.mdl`
3. the entity's `Material` key
4. the model's default material
5. the engine default, plain white

Re-importing keeps slot materials by slot name. At runtime, `SkinnedModelEntity::SetSlotMaterialPath(slot, path)` overrides a slot; an empty path removes the override.

### Sockets, colliders and child models

- **Sockets** are named attachment points on a bone. `SkinnedModelEntity::GetSocketModelMatrix(name, matrix)` gives a socket's transform in the current pose.
- **Colliders** saved in the model are used when the entity has no `Collider` key. Colliders on the root form the entity's body; colliders on bones follow the animation as kinematic bodies.
- **Child models** are other `.mdl` files attached to a bone (or the root), like a gun in a character's hands. Each can play its own animation. Drive them with `SetChildAnimation` and the `SetChildAnim*` functions.

### LODs

A model can have several levels of detail. LOD *n* is drawn once the model's bounding sphere covers less than that level's screen size (a fraction of the screen height). There are two ways to get them:

- **Generated**: set the levels and triangle ratios in the Model tab and the editor simplifies the meshes with meshoptimizer. They are generated again on re-import.
- **Authored**: name meshes `<base>_LOD1`, `<base>_LOD2`, ... in the source file. The importer turns them into LODs of `<base>`. They must be in the same space as the base mesh.

The `LodBias` game setting scales the screen sizes. `SceneObject::forcedLod` pins one level.

## HDR skies

An `.hdr` (equirectangular, Radiance RGBE) imports to `.env`. The importer bakes the sky cube (BC6H), a GGX-prefiltered reflection cube and SH9 irradiance up front, so the runtime only uploads them. A 4K image takes about 20 seconds with a Debug editor. Set it as a `SkyboxEntity`'s `Environment`. See [Rendering](rendering.md#sky-and-ambient-light).

## Sounds

Imported sounds are stored as QOA (about 3.2 bits per sample, near-transparent) at their source sample rate, mono or stereo. Clips of 8 seconds or more and all music stay compressed in memory and are decoded while they play.

Each `.snd` can name a [sound class](audio.md#sound-classes). Set it in the Sound tab (double-click the sound). Reimporting keeps it.

## Physics materials

A `.physmat` says how a surface behaves physically. A material points at one with `PhysicsMaterial = "physics/brick.physmat"`.

```txt
PhysicsMaterial {
    Density = 1900
    Absorption = "0.03,0.04,0.07"
    Scattering = 0.05
    Transmission = "0.015,0.015,0.015"
}
```

| Key | Meaning | Default |
| --- | --- | --- |
| `Density` | kg/m³ | 1000 |
| `Absorption` | share of sound energy absorbed on reflection, 0-1, low/mid/high band | `0.1,0.2,0.3` |
| `Scattering` | share of reflected sound scattered diffusely, 0-1 | 0.05 |
| `Transmission` | share of sound passing through, 0-1, low/mid/high band | `0.1,0.05,0.03` |

The bands are about 400 Hz, 2.5 kHz and 15 kHz. The acoustic values drive [Steam Audio](audio.md#spatial-audio) occlusion and reflections. The Physics Material tab has presets (brick, concrete, wood, metal, glass, ...) with typical values.

## Pak encryption

Paks can be encrypted with a 32-byte key (64 hex characters). The key is compiled into the engine through `KES_PAK_ENCRYPTION_KEY`. Encrypted and plain paks can be mixed.

:::caution
Encryption hides the bytes from casual extraction. It isn't signing: it doesn't stop tampering, and the key is in the executable.
:::
