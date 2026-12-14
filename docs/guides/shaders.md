---
title: Shaders
description: Custom material shaders in Slang, the .shader descriptor, and the Shader Graph tab.
sidebar:
  order: 7
---

Most materials need no shader code: a `.mat` file with textures and values uses the engine's PBR program. Write a shader when a material needs something the `.mat` keys can't express, such as scrolling UVs, a dissolve effect or a toon ramp.

Shaders are written in [Slang](https://shader-slang.org) and compiled at build time by `slangc` for every enabled backend (SPIR-V for Vulkan, DXBC SM 5.0 for D3D11). Nothing is compiled at runtime. Compile errors show up as build errors.

## Writing one

Copy `engine/shaders/mesh_fallback.slang` into your content folder and change it. Every `.slang` file under the game's content folder with entry points is compiled and copied next to its source.

```hlsl
// content/shaders/scroll.slang
#include "kes_common.slang"

struct VSOutput
{
    float4 position      : SV_Position;
    float3 worldPosition : TEXCOORD1;
    float3 worldNormal   : NORMAL;
    float4 color         : COLOR0;
    float2 uv            : TEXCOORD0;
};

[shader("vertex")]
VSOutput vsMain(MeshVertexInput input)
{
    MeshVertexResult v = KesMeshVertex(input);   // skinning and transforms
    VSOutput o;
    o.position = v.clipPosition;
    o.worldPosition = v.worldPosition;
    o.worldNormal = v.worldNormal;
    o.color = v.color;
    o.uv = v.uv + float2(KesTime() * 0.1, 0.0);
    return o;
}

[shader("fragment")]
float4 psMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    SurfaceInput s;
    s.worldPosition = input.worldPosition;
    s.worldNormal = input.worldNormal;
    s.vertexColor = input.color;
    s.uv = input.uv;
    s.frontFace = isFrontFace;
    return KesShadeSurface(s);   // the full engine material and lighting
}
```

Then a `.shader` descriptor points at it:

```txt
Shader {
    Name = "Scroll"
    Source = "shaders/scroll.slang"
}
```

And the material uses the descriptor:

```txt
Material {
    Shader = "shaders/scroll.shader"
    BaseTexture = "textures/water.tex"
}
```

`VertexShader` and `PixelShader` in the descriptor override one stage with another file. A stage that isn't provided falls back to `mesh_fallback.slang`.

## Changing the surface, keeping the lighting

Usually you want the engine's lighting and only change what the surface is. Split `KesShadeSurface` into its two halves:

```hlsl
[shader("fragment")]
float4 psMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    SurfaceInput s = /* ... as above ... */;

    KesSurface m = KesMaterialSurface(s);   // filled from the .mat values and textures
    m.roughness = 0.1;
    m.emissive += float3(0.2, 0.6, 1.0) * (sin(KesTime() * 4.0) * 0.5 + 0.5);
    return KesShadeMaterial(s, m);          // lights, shadows, ambient, fog
}
```

`KesSurface` has `baseColor`, `alpha`, `emissive`, `normal` (world space), `metallic`, `roughness` and `occlusion`. `KesTangentNormal(s, tangentNormal)` turns a tangent-space normal into a world normal.

Other helpers in `kes_common.slang`:

| Function | |
| --- | --- |
| `KesTime()` | seconds since the first frame |
| `KesApplyFog(color, worldPos)` | fog from the active fog volume |
| `KesAmbientIrradiance(n)` | diffuse ambient light from the sky |
| `KesSampleEnvironment(dir, roughness)` | sky reflection, with the environment rotation applied |
| `KesEnvironmentBRDF(f0, roughness, NoV)` | split-sum BRDF term |
| `KesUnpackNormal(xy)` | normal from a two-channel normal map |

Engine bindings (`SceneCB`, `ModelCB`, `MaterialCB`, textures) are listed at the top of `kes_common.slang`.

## Rules

- Entry points are `[shader("vertex")] vsMain` and `[shader("fragment")] psMain`.
- Matrices are row-major and multiplied as `mul(vector, matrix)`.
- Files without entry points are include files. They aren't compiled on their own, but editing one rebuilds the shaders that include it.
- `KES_TARGET_SPIRV` and `KES_TARGET_DXBC` are defined for the rare backend-specific line.
- The shadow and depth prepass don't run material shaders. Alpha or normals changed in a shader don't affect shadows, AO or screen-space reflections.

## Shader Graph

The Shader Graph tab in the editor builds these shaders from nodes, with a live preview drawn by the engine renderer. **File > New > Shader Graph**, or open a `.mat` to start a graph from its values.

**Shader > Export Material** writes `materials/<name>.mat` and, when the graph drives the surface, `shaders/<name>.shader` and `shaders/<name>.slang`. The next game build compiles the shader. Save the graph (`.slangnodes`) next to the material to keep the nodes; graph files are left out of packages.

The preview needs `slangc`. The editor looks under `external/slang`, on `PATH` and in `VULKAN_SDK`, or use **Shader > Locate slangc**.
