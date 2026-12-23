---
title: KES Editor
description: Build maps, import assets and edit every asset type in the KES Editor.
sidebar:
  order: 3
---

The KES Editor (`kes-editor`) is a Qt 6 brush editor in the style of Hammer. It is also where assets are imported and where every engine asset type is edited, each in its own tab. The 3D map view and the asset previews are drawn by the engine renderer, so they look like the game.

## Opening a project

On first start the editor asks for the game's `.kproject` (here `game/kes.kproject`) and reopens it afterwards. Change it with **File > Open Project** (Ctrl+Shift+O). Paths in the editor are relative to the project's `AssetRoot`, usually `content/`.

## Building a map

1. Draw brushes with the Block tool (Shift+B): pick a shape in Tool Options, then drag in a 2D view or on a surface in the 3D view.
2. Apply materials: drag a `.mat` from the Asset Browser onto a face (Shift to cover the whole object), or use the Material tool (Shift+A).
3. Place entities with the Entity tool (Shift+E), or drag a `.mdl`, `.kfx` or `.snd` from the Asset Browser into a view.
4. Wire entities together on the **Outputs** tab of Properties ([MapScript](mapscript.md)).
5. Save the `.map` under `content/maps/` and press **F9** to compile the `.mapc` next to it.

The game loads only the `.mapc`. The `.map` stays in the content folder but is left out of packages.

Compile from a script without opening the editor:

```sh
kes-editor --compile game/content/maps/startup.map game/content/maps/startup.mapc
```

It uses the nearest `.kproject` above the map.

The map autosaves every 3 minutes to `<user data>/KES Editor/autosave/` without touching your file. **Alt+P** checks the map for problems.

### Units and axes

The editor works in Hammer units: Z up, right-handed, 1 unit = 1 inch. The engine converts on load to Y up, left-handed, meters (`ENGINE_MAP_UNIT_SCALE`, 0.0254 by default). A 72-unit player is about 1.83 m tall.

### Controls

| | |
| --- | --- |
| 3D view | hold right mouse to look, WASD to fly, E/Q up/down, wheel changes speed |
| 2D views | middle or right mouse, or Space+left mouse, to pan; wheel to zoom |
| Tools | Shift+S select, Shift+E entity, Shift+B block, Shift+X clip, Shift+V vertex, Shift+A material |
| Grid | `[` `]` smaller/bigger, Shift+W snap on/off, Ctrl+B snap selection |
| Edit | Ctrl+D duplicate, Del delete, Ctrl+X/C/V cut/copy/paste (also between maps), arrows and PgUp/PgDn nudge |
| Select | Ctrl+A all, Ctrl+Shift+A none, Ctrl+Shift+E all of the same class |
| Brushes | Ctrl+Shift+C carve, Ctrl+H hollow, Ctrl+T tie to entity, Ctrl+Shift+W move to world, Ctrl+M transform, Ctrl+L / Ctrl+I flip |
| Visibility | H hide selected, Shift+H hide others, U unhide all |
| Views | Shift+Z maximize view, Ctrl+E center on selection, Alt+1/2/3 Shaded/Unlit/Lit |
| Map | Alt+P check for problems, F9 compile, Ctrl+Shift+R reload entity classes |

Clicking a selected object again in a 2D view switches its handles between scale and rotate. Esc cancels a drag.

- **Clip tool**: drag a line across the selection, Tab picks the side to keep, Enter clips.
- **Vertex tool**: drag corners. Brushes stay convex.
- **Material tool**: click a face to apply the current material, Shift+click for the whole object, Alt+click to pick a face's material, Ctrl+click to select faces. Tool Options set scale, offset and rotation.

The **Lit** view uses the map's lights, sky, shadows and post processing.

### Brush entities

Select brushes and press Ctrl+T to tie them to a solid entity class: `BrushEntity` for doors and moving parts, `TriggerEntity`, `FogVolumeEntity` or `PostProcessVolumeEntity` for volumes.

## Asset Browser

The bottom dock shows the content folder. Double-click an asset to open it in its tab. Types without a tab open in another program: `.rml`, `.rcss`, shaders and `.dec` files in VS Code with the game folder as workspace, images and sounds in the system default app.

- Click a folder in the path bar to go there, click `›` for its subfolders, or click the empty part of the bar to type a path.
- Alt+Left/Right or the mouse side buttons go back and forward; Alt+Up goes to the parent.
- Right-click a folder > **Set Color** to colour it. Colours are stored per user, not in the content.
- **+ Add** (or **Assets > New**) creates a material, shader graph material, physics material, map, particle system, animation graph, UI panel, menu, HUD or style sheet from a template.

## Importing

**Assets > Import** (Ctrl+Shift+I), the browser's Import button, or dropping files on the window. Imports run in the background; progress and errors go to the Console.

| Source | Result | Folder |
| --- | --- | --- |
| `.fbx`, `.gltf`, `.glb`, `.obj` | `.mdl` | `meshes/` |
| `.png`, `.jpg`, `.jpeg`, `.bmp`, `.tga` | `.tex` | `textures/` |
| `.hdr` | `.env` | `textures/environments/` |
| `.wav`, `.mp3`, `.ogg` | `.snd` | `sounds/` |

When the browser has a subfolder open, imports go there instead. Animations in glTF and FBX files become `<model>_<clip>.anim` next to the model. FBX files are converted to glTF by `FBX2glTF` first, which comes with the external binaries.

Re-importing a file keeps the settings made in the editor: texture group and overrides, material slot assignments, LOD settings.

See [Assets](assets.md) for what each format holds.

## Tabs

| Tab | Opens | |
| --- | --- | --- |
| Map | `.map` | always the first tab |
| Model | `.mdl` | material slots, sockets, colliders, child models, LODs, clip preview |
| Texture | `.tex` | texture group, compression and overrides, with a live preview of the cooked result |
| Shader Graph | `.slangnodes`, `.mat` | node-based material shaders, see [Shaders](shaders.md#shader-graph) |
| Physics Material | `.physmat` | density and acoustic values, with presets |
| Sound | `.snd` | format and length, sound class |
| Sound Class | `.sndclass` | see [Audio](audio.md#sound-classes) |
| Animation Graph | `.ag` | blend trees and state machines, see [Animation](animation.md) |
| Particle System | `.kfx` | see [Particles](particles.md#editor) |
| Input Map | `.imap` | actions and bindings |
| Localization | `.po` | every language side by side, see [Localization](localization.md#editor) |
| RML Preview | `.rml` | right-click > Preview. Read-only, reloads on save. |

The menus of the current tab appear between File and Assets.

## Entity definitions

The editor reads entity classes from `.dec` files, in this order (later ones override earlier ones):

1. `entities/` next to the editor executable: `base.dec` (shared key sets) and `kes.dec` (engine classes)
2. `<user data>/KES Editor/entities/`, including `user.dec` written by **Tools > New Entity Class**
3. the project's `EntityDefPaths` folders, `editor/` next to the `.kproject` by default

Files reload when saved. Generate the game's file from C++ headers rather than writing it by hand, see [Editor definitions](entities.md#editor-definitions).

## Building the game

The **Build** button (right end of the Asset Browser / Console / Problems tabs) and **Tools > Build Launcher** build the whole game with a profile from `build-profiles/`. See [Packaging](packaging.md#build-launcher).

## Not done yet

- Textures are only projected world-aligned. There is no face-aligned mapping, fit or texture lock.
- No displacements or overlays.
- Compiling a map blocks the editor until it's done.
