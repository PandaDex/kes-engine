---
title: Post processing
description: Exposure, bloom, colour grading, tonemapping, screen-space effects, volumes and code layers.
sidebar:
  order: 6
---

Post-process settings live in `PostProcessSettings` (`scene.h`). The renderer uses one resolved set per frame, built from:

1. **Defaults**: `Scene::GetPostProcessDefaults()`. Change them from game code for a level-wide look.
2. **Layers**, applied over the defaults in ascending priority. Each layer sets only the fields in its `overrides` mask and blends them in by its `weight` (0-1). Boolean fields switch once the weight passes 0.5.
   - `PostProcessVolumeEntity` submits a layer every frame while the camera is inside it.
   - Game code can add layers that stay until removed, also across map loads.

## Volumes

`PostProcessVolumeEntity` is a brush volume. It applies while the camera is inside, fading in over `BlendDistance` meters outside it. `Unbound` makes it apply everywhere. `Priority` and `Weight` work as for layers.

Every setting below is a key on the volume. A key left empty isn't overridden, so a volume can change just the vignette and leave everything else alone. The editor has a dedicated inspector for volumes with per-setting override toggles.

Inputs: `Enable`, `Disable`, `Toggle`, `SetWeight` (float).

## Layers from code

```cpp
PostProcessLayer hurt;
hurt.overrides = PostProcessOverride_VignetteIntensity | PostProcessOverride_VignetteColor;
hurt.settings.vignetteIntensity = 0.7f;
hurt.settings.vignetteColor[0] = 0.5f;   // reddish edges
hurt.priority = 100;
hurt.weight = 0.0f;
PostProcessLayerId id = game->scene->AddPostProcessLayer(hurt);

// each frame
if (PostProcessLayer* layer = game->scene->FindPostProcessLayer(id))
    layer->weight = damageFlash;

// when done
game->scene->RemovePostProcessLayer(id);
```

Code layers win priority ties with volumes. `SubmitPostProcessLayer` adds a layer for the current frame only, which is how volumes do it.

## Settings

### Exposure

| Field | Default | |
| --- | --- | --- |
| `exposureCompensation` | 0 | EV added on top of manual or auto exposure |
| `autoExposure` | true | eye adaptation |
| `autoExposureMin`, `autoExposureMax` | -5, 3 | range of average scene luminance (log2, EV) the eye adapts to |
| `adaptationSpeedUp`, `adaptationSpeedDown` | 3, 1 | per second, towards brighter / darker |

Auto exposure builds a luminance histogram on the GPU, averages the pixels between the 40th and 95th percentile and maps the result to middle grey. It needs compute on the graphics queue; without it the manual exposure is used and a message is logged.

Call `Scene::ResetExposureAdaptation()` after a teleport or a camera cut so the eye snaps to the new view instead of adapting over a second. Map loads do it for you.

### Bloom

| Field | Default | |
| --- | --- | --- |
| `bloomIntensity` | 0.05 | share of the blurred image in the result. 0 = off. |
| `bloomRadius` | 1 | filter scale, about 0.5-2 |

There is no threshold: the whole image is blurred and blended in, so the brightest areas bloom most. The method is the one from Call of Duty: Advanced Warfare (13-tap downsample, tent upsample, up to 6 levels).

### Vignette

| Field | Default | |
| --- | --- | --- |
| `vignetteIntensity` | 0 | 0 = off, 1 = strong |
| `vignetteSmoothness` | 0.5 | falloff, 0-1 |
| `vignetteColor` | black | |

### Colour grading

Before the tonemap, in scene-linear colour:

| Field | Default | |
| --- | --- | --- |
| `temperature` | 0 | white balance, -1 cooler to 1 warmer |
| `tint` | 0 | -1 green to 1 magenta |
| `saturation` | 1 | 0 = grey |
| `contrast` | 1 | around middle grey, in log space |
| `colorFilter` | 1 1 1 | RGB multiply |

After the tonemap, in display-linear colour:

| Field | Default | |
| --- | --- | --- |
| `lift` | 0 0 0 | added to the shadows, -1..1 |
| `gamma` | 1 1 1 | above 1 brightens the midtones |
| `gain` | 1 1 1 | scales the highlights |

### Tonemapper

`tonemapper`: `ACES` (Hill's fit, default), `AgX`, `Neutral` (Khronos PBR Neutral), `Reinhard` or `None` (clamp). In a volume it's a number: 0 ACES, 1 AgX, 2 Neutral, 3 Reinhard, 4 None.

### Sharpening

`sharpen`, 0-1. AMD's contrast adaptive sharpening, run inside the tonemap pass. Useful with TAA or a resolution scale below 100.

## Screen-space effects

AO, contact shadows and reflections share a depth and normal prepass of the opaque objects. It only runs when one of them is on. Transparent objects and particles aren't in the prepass and get none of these effects. The prepass reads the `.mat` surface, so normals or roughness changed by a custom shader aren't seen there.

Each effect has a player setting (`bAmbientOcclusion`, ...) that turns it off entirely, and post-process fields that tune or disable it per scene.

### Ambient occlusion

| Field | Default | |
| --- | --- | --- |
| `ambientOcclusionIntensity` | 1 | exponent on the AO term. 0 = off. |
| `ambientOcclusionRadius` | 0.5 | meters |

12 samples over the normal's hemisphere, then a depth-aware blur. Darkens ambient light and environment reflections, not direct light.

### Contact shadows

`contactShadowLength`, meters, default 0.3. 0 = off. A short ray towards the sun catches small shadows the shadow maps miss. It applies to the shadowed sun, or else the first directional light.

### Reflections

| Field | Default | |
| --- | --- | --- |
| `reflectionIntensity` | 1 | 0 = off |
| `reflectionMaxRoughness` | 0.5 | rougher surfaces keep the environment reflection |
| `reflectionMaxDistance` | 30 | meters a ray travels |

Rays march against the prepass depth and shade hits from the previous frame's image, so reflections show from the second frame after they're turned on. They fade at the screen edges, with distance and for rays pointing at the camera.

### Depth of field

| Field | Default | |
| --- | --- | --- |
| `depthOfFieldFocusDistance` | 10 | meters, sharp here |
| `depthOfFieldFocusRange` | 10 | meters from the focus to full blur |
| `depthOfFieldMaxBlur` | 0 | blur radius in percent of the screen height, up to 5. 0 = off. |

### Motion blur

`motionBlurIntensity`, default 0 (off). 1 blurs along a whole frame's camera motion, capped at 5% of the screen. Only camera motion blurs; moving objects don't blur on their own.
