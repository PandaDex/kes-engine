---
title: Rendering
description: Materials, lights, shadows, sky, decals, fog, culling, anti-aliasing and graphics settings.
sidebar:
  order: 5
---

Both backends, Vulkan and Direct3D 11, draw the same frame from the same Slang shaders. Which one runs is decided at startup (see [Renderer backends](packaging.md#renderer-backends)). Game code doesn't talk to the renderer directly. It fills the [Scene](../api/scene.md) (objects, lights, decals, sky, fog, post-process settings) and the renderer draws it.

## Materials

Shading is metallic/roughness PBR: GGX specular, height-correlated Smith visibility, Schlick Fresnel and Lambert diffuse. A `.mat` file sets the inputs:

```txt
Material {
    BaseTexture = "textures/brick.ktex"
    NormalTexture = "textures/brick_n.ktex"
    Roughness = 0.7
    PhysicsMaterial = "physics/brick.physmat"
}
```

| Key | Default | Meaning |
| --- | --- | --- |
| `BaseColor`, `BaseTexture` | white | albedo and alpha. The texture is sRGB. |
| `Metallic` | 0 | 0 = dielectric, 1 = metal |
| `Roughness` | 0.8 | 0 = mirror, 1 = fully rough |
| `NormalTexture`, `NormalScale` | none, 1 | tangent-space normal map, +Y up (OpenGL / glTF convention) |
| `MetallicRoughnessTexture` | none | G = roughness, B = metallic (glTF), multiplied with the values above |
| `OcclusionTexture`, `OcclusionStrength` | none, 1 | ambient occlusion in R. Only darkens ambient light. |
| `Emissive`, `EmissiveTexture`, `EmissiveIntensity` | black, none, 1 | emitted light, can go above 1 |
| `AlphaCutoff` | 0 | alpha test threshold. Also cuts shadows. |
| `Lit` | true | false = unlit, base color plus emissive |
| `Transparent` | false | alpha blending |
| `DoubleSided` | false | no back-face culling |
| `CastShadows` | true | transparent materials never cast shadows |
| `Shader` | none | a `.shader` with a custom program, see [Shaders](shaders.md) |
| `PhysicsMaterial` | none | a `.physmat`. Not used for rendering. |

Normal mapping needs no vertex tangents; the tangent frame comes from screen-space derivatives. Textures are sampled with anisotropic filtering.

## Lights

`LightEntity` places a light in a map. From code, add one to the scene:

```cpp
Light light;
light.type = LightType::Spot;
light.transform.position = { 0.0f, 3.0f, 0.0f };
light.transform.rotation = { -1.57f, 0.0f, 0.0f };   // pitch -90°: pointing down
light.color[0] = 1.0f; light.color[1] = 0.9f; light.color[2] = 0.7f;
light.intensity = 4.0f;
light.range = 12.0f;
light.spotAngle = 50.0f;
light.castShadows = true;
uint32_t id = game->scene->CreateLight(light);
```

- Up to 4 directional lights a frame. Point and spot lights go through a clustered light list: up to 4096 a frame, 255 per cluster. Each pixel only loops over the lights of its cluster.
- `intensity` scales `color`. A white surface facing a light of intensity 1 is lit to 1.0 before tonemapping.
- Point and spot falloff is smooth and reaches zero at `range`.
- `spotAngle` is the full cone in degrees. The soft edge starts at 75% of it.
- `castShadows` defaults to on for directional and spot lights and off for point lights in the editor, because a point light takes six shadow tiles.

For short flashes (muzzle flashes, sparks) there is a cheaper path: `Scene::SubmitPointLight` adds a shadowless point light for one frame. Particle lights use the same path. See [Particles](particles.md#particle-lights).

## Shadows

| `ShadowQuality` | Sun cascades | Local shadow atlas | Largest local tile |
| --- | --- | --- | --- |
| 0 Off | none | none | |
| 1 Low | 2 × 1024 | 2048² | 512 |
| 2 Medium | 3 × 2048 | 4096² | 512 |
| 3 High (default) | 4 × 2048 | 4096² | 1024 |

- **Sun**: the first shadow-casting directional light gets cascaded shadow maps over `ShadowDistance` meters (default 60). Cascades are snapped to whole texels so shadows don't shimmer as the camera moves.
- **Local lights**: shadow-casting spot and point lights get tiles in one atlas, one for a spot, six for a point light. Tile size follows the light's size on screen. Up to 128 tiles a frame, nearest lights first; when they don't fit, the farthest lights' tiles shrink first.
- **Caching**: atlas tiles are kept between frames. A light's tiles are redrawn only when the light changes or a shadow caster in its range moves, appears or disappears. A still scene draws no local shadow maps at all. Animated models count as moving every frame they animate.
- **Filtering**: 3×3 PCF, slope-scaled depth bias and a normal offset.

## Sky and ambient light

A `SkyboxEntity` sets the sky. Without an environment it draws a gradient (top, horizon and bottom colours, plus a sun disc). Ambient light and reflections come from the sky: 9 spherical-harmonic coefficients for diffuse light and a prefiltered reflection cube for specular. They are rebuilt only when the sky changes. `AmbientIntensity` scales both.

The gradient's sun disc is only drawn; it lights nothing. Use a directional light for sunlight.

Without a sky entity, `app.sceneState.ambient` is used as a flat ambient colour (0.25 grey by default).

### HDR environments

Set the skybox's `Environment` to a `.kenv` (imported from an `.hdr`) and it replaces the gradient:

- the background samples the environment's sky cube, times `SkyIntensity`
- ambient light and reflections use its baked SH9 and reflection cube, times `AmbientIntensity`
- `EnvironmentRotation` turns everything about the vertical axis, at no cost

The sun in an HDR image lights the scene through ambient light and reflections but casts no shadows. Add a directional light for shadows, and lower one of the two so the sun isn't counted twice.

## Decals

`DecalEntity` projects a material onto opaque lit surfaces inside a box.

- `Material` is a normal `.mat`. Its base texture's alpha masks every channel, tinted by `BaseColor` × `Color`. The normal map and metallicRoughness texture apply too, and `Emissive` is added.
- `Size` is width, height and projection depth in meters. The decal projects along the entity's direction, like a spot light. Roll turns the image.
- Surfaces turned away fade out between `AngleFadeStart` and `AngleFadeEnd` degrees. `DepthFade` softens the front and back of the box. `FadeDistance` fades it out with camera distance.
- Higher `SortOrder` draws over lower.
- `AffectBaseColor`, `AffectNormal`, `AffectSurface` and `AffectEmissive` switch channels off, for example a wet patch that only changes roughness.

Decals are blended into the surface before lighting, so lights, AO and reflections all see them. Transparent and unlit materials don't receive decals, and neither do animated models by default (`ReceiveDecals` on the model entity changes that).

Up to 1024 visible decals a frame and 255 per cluster. Decal textures are copied into atlases the first time they are seen. A square, cooked `.ktex` in the matching group is copied as is; anything else is re-encoded, which costs a moment at load.

From code: `Scene::CreateDecal`, `FindDecal`, `RemoveDecal`.

## Fog

`FogVolumeEntity` is a brush volume. While the camera is inside, fog blends linearly from `Near` to `Far` meters in `Color`. When volumes overlap, the higher `Priority` wins.

## Occlusion culling

Objects hidden behind other objects aren't drawn. The test runs on the CPU every frame with Intel's Masked Occlusion Culling (SSE, AVX2 or AVX-512), so the result is for the current frame and nothing pops in late.

Which objects occlude is set per object (`SceneObject::occluder`, the `Occluder` key on model and brush entities):

| Mode | Occludes |
| --- | --- |
| `Auto` (default) | static, opaque and at least 8% of the screen height. Brush geometry qualifies on its own. |
| `Always` | even when small or not opaque |
| `Never` | never |

`occlusionCulled = false` (`OcclusionCulled` key) keeps an object from being hidden by others. Skinned models and particles never occlude, but they are culled by their animated bounds. Shadow passes still draw occluded objects, since they can cast visible shadows.

Turn it off with the `bOcclusionCulling` setting. It is only available on x86-64. In debug builds **F5** toggles it.

## Anti-aliasing

`AntiAliasing` sets the MSAA sample count (1, 2, 4, 8). `PostAntiAliasing` adds one post pass on top, and the two can be combined:

| Mode | What it does |
| --- | --- |
| `Off` | |
| `FXAA` | FXAA 3.11, one pass. Cheap, smooths every high-contrast edge, softens textures and text a little. |
| `CMAA2` | Intel's Conservative Morphological AA 2. Changes far fewer pixels than FXAA and stays sharper. Needs compute on the graphics queue. |
| `TAA` | temporal AA on the HDR scene. Smoothest, but softens the image and can ghost on fast-moving objects. Pair it with `sharpen` around 0.3-0.5. |

The UI is never anti-aliased by these passes.

## Resolution scale

The scene renders at the window size times `ResolutionScale` (percent) and is upscaled to the window. The UI always draws at full resolution. Sharpening helps below 100.

## Graphics settings

All of these are [GameSettings](settings.md), saved per player and applied live with `ApplySettings`:

| Setting | Values |
| --- | --- |
| `ShadowQuality` | 0-3 |
| `ShadowDistance` | meters |
| `AntiAliasing` | MSAA samples: 1, 2, 4, 8 |
| `PostAntiAliasing` | `Off`, `FXAA`, `CMAA2`, `TAA` |
| `AnisotropicFiltering` | 1-16 |
| `ResolutionScale` | percent |
| `LodBias` | multiplier on LOD screen sizes |
| `bBloom`, `bAmbientOcclusion`, `bContactShadows`, `bScreenSpaceReflections`, `bDepthOfField`, `bMotionBlur` | post effects, see [Post processing](post-processing.md) |
| `bOcclusionCulling` | |

Values the GPU doesn't support are clamped.

## Frame order

For reference when profiling:

1. Shadow maps: sun cascades and the atlas tiles that need redrawing
2. Depth and normal prepass, when a screen-space effect is on
3. Screen-space AO, contact shadows and reflections
4. Scene in HDR with MSAA: sky, opaque front to back, transparent back to front, particles
5. MSAA resolve
6. TAA, depth of field, motion blur
7. Auto exposure histogram
8. Bloom
9. Tonemap: sharpening, bloom, exposure, vignette, colour grading, tonemapper, lift/gamma/gain
10. FXAA or CMAA2
11. UI
