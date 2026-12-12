// KES shared shader declarations and PBR shading.
//
// Every mesh-family shader (engine built-ins and game material shaders) includes
// this file so the constant buffer layouts match the C++ side in every backend
// (render::SceneCBData etc., engine/render_common.h). Bindings are declared for
// both D3D (register) and Vulkan (vk::binding) so the same source compiles to
// DXBC and SPIR-V without per-backend edits.
//
//   set 0  b0 SceneCB, b1 ModelCB, b2 MaterialCB, t8 clustered local lights, t9 cluster grid, t12 decals
//   set 1  t0-t4 material textures (base, normal, metallicRoughness, occlusion, emissive)
//   set 2  t5 environment cube, t6 sun cascades, t7 local shadow atlas, s5 linear clamp, s6 shadow compare,
//          t10 screen-space lighting (r = AO, g = sun contact shadow), t11 screen-space reflections,
//          t13-t15 decal atlases (base color, normal, metallicRoughness)
//
// Matrices are row-major and multiplied as mul(vector, matrix). Lighting is in
// linear HDR; the tonemap pass (blit.slang) maps it to the display.

#pragma once

#include "kes_scene.slang"

[[vk::binding(1, 0)]]
cbuffer ModelCB : register(b1)
{
    row_major float4x4 uWorldViewProj;
    row_major float4x4 uWorld;
    float4 uSkinInfo;    // x = skinned, z = 1 no decals
    row_major float4x4 uSkinMatrices[128];
};

[[vk::binding(2, 0)]]
cbuffer MaterialCB : register(b2)
{
    float4 uBaseColor;
    float4 uEmissive;          // rgb = emissive, a = alpha cutoff
    float4 uPbr;               // x = metallic, y = roughness, z = normal scale, w = occlusion strength
    uint4 uMaterialFlags;      // x = MaterialFlags (material.h)
};

static const uint kMaterialFlagLit = 1u;
static const uint kMaterialFlagTransparent = 2u;
static const uint kMaterialFlagDoubleSided = 4u;
static const uint kMaterialFlagHasBase = 8u;
static const uint kMaterialFlagHasNormal = 16u;
static const uint kMaterialFlagHasMetallicRoughness = 32u;
static const uint kMaterialFlagHasOcclusion = 64u;
static const uint kMaterialFlagHasEmissive = 128u;

float KesTime()
{
    return uEnvironmentParams.z;
}

bool KesMaterialHas(uint flag)
{
    return (uMaterialFlags.x & flag) != 0u;
}

// Clustered point and spot lights and decals (render_common.cpp BuildClusters).
// The grid starts with a light header per cluster, then a decal header per
// cluster, each (first index << 8) | count; the indices follow.
[[vk::binding(3, 0)]] StructuredBuffer<GPULight> uClusterLights : register(t8);
[[vk::binding(4, 0)]] StructuredBuffer<uint> uClusterGrid : register(t9);

uint KesClusterCount()
{
    int3 dims = int3(uClusterParams.xyz);
    return uint(dims.x * dims.y * dims.z);
}

uint KesClusterIndex(float3 worldPos)
{
    int3 dims = int3(uClusterParams.xyz);
    float4 clip = mul(float4(worldPos, 1.0), uViewProj);
    float2 ndc = clip.xy / max(clip.w, 1e-4);
    float viewZ = dot(worldPos - uCameraPosition.xyz, uCameraForward.xyz);
    int x = clamp(int(floor((ndc.x * 0.5 + 0.5) * dims.x)), 0, dims.x - 1);
    int y = clamp(int(floor((ndc.y * 0.5 + 0.5) * dims.y)), 0, dims.y - 1);
    int z = clamp(int(floor(log(max(viewZ, uClusterDepth.x) / uClusterDepth.x) * uClusterDepth.y)), 0, dims.z - 1);
    return uint((z * dims.y + y) * dims.x + x);
}

uint KesClusterHeader(float3 worldPos)
{
    return uClusterGrid[KesClusterIndex(worldPos)];
}

uint KesClusterLightIndex(uint header, uint i)
{
    return uClusterGrid[KesClusterCount() * 2u + (header >> 8) + i];
}

// Same falloff as the regular point lights.
float KesPointAttenuation(float dist, float range)
{
    float x = dist / range;
    float window = saturate(1.0 - x * x * x * x);
    return window * window / (1.0 + 4.0 * x * x);
}

// Direction to the light and its falloff (range window, spot cone) at worldPos.
float KesLightAttenuation(GPULight light, float3 worldPos, out float3 l)
{
    if (light.params.x < 0.5)
    {
        l = -normalize(light.direction.xyz);
        return 1.0;
    }
    float3 toLight = light.position.xyz - worldPos;
    float dist = length(toLight);
    l = toLight / max(dist, 0.0001);
    if (dist >= light.position.w)
        return 0.0;
    float attenuation = KesPointAttenuation(dist, light.position.w);
    if (light.params.x > 1.5)
        attenuation *= smoothstep(light.direction.w, light.params.y, dot(-l, normalize(light.direction.xyz)));
    return attenuation;
}

// Material textures: combined texture + sampler (set 1 on Vulkan, t0-t4/s0-s4 on D3D).
[[vk::binding(0, 1)]] Sampler2D uBaseTexture : register(t0);
[[vk::binding(1, 1)]] Sampler2D uNormalTexture : register(t1);
[[vk::binding(2, 1)]] Sampler2D uMetallicRoughnessTexture : register(t2);
[[vk::binding(3, 1)]] Sampler2D uOcclusionTexture : register(t3);
[[vk::binding(4, 1)]] Sampler2D uEmissiveTexture : register(t4);

// Frame-global resources (set 2 on Vulkan).
[[vk::binding(0, 2)]] TextureCube<float4> uEnvironmentMap : register(t5);
[[vk::binding(1, 2)]] Texture2DArray<float> uCascadeShadowMap : register(t6);
[[vk::binding(2, 2)]] Texture2DArray<float> uLocalShadowMap : register(t7);
[[vk::binding(3, 2)]] SamplerState uLinearClampSampler : register(s5);
[[vk::binding(4, 2)]] SamplerComparisonState uShadowSampler : register(s6);
[[vk::binding(5, 2)]] Texture2D<float4> uScreenLighting : register(t10);
[[vk::binding(6, 2)]] Texture2D<float4> uScreenReflections : register(t11);

[[vk::binding(7, 2)]] Texture2D<float4> uDecalBaseAtlas : register(t13);
[[vk::binding(8, 2)]] Texture2D<float4> uDecalNormalAtlas : register(t14);
[[vk::binding(9, 2)]] Texture2D<float4> uDecalMaskAtlas : register(t15);
[[vk::binding(10, 2)]] Texture2D<float4> uRefractionColor : register(t16);
[[vk::binding(11, 2)]] Texture2D<float> uRefractionDepth : register(t17);

// Screen-space reflection of the opaque surface at this pixel: rgb radiance, a = weight.
float4 KesScreenReflection(float3 worldPos)
{
    if (!KesScreenReflectionsEnabled() || KesMaterialHas(kMaterialFlagTransparent))
        return float4(0.0, 0.0, 0.0, 0.0);
    return uScreenReflections.SampleLevel(uLinearClampSampler, KesScreenUV(worldPos), 0.0);
}

// AO (r) and the sun's contact shadow (g) of the opaque surface at this pixel.
// Transparent surfaces aren't in the depth prepass and get none.
float2 KesScreenLighting(float3 worldPos)
{
    if ((!KesScreenAOEnabled() && !KesContactShadowsEnabled()) || KesMaterialHas(kMaterialFlagTransparent))
        return float2(1.0, 1.0);
    return uScreenLighting.SampleLevel(uLinearClampSampler, KesScreenUV(worldPos), 0.0).rg;
}

struct MeshVertexInput
{
    [[vk::location(0)]] float3 position    : POSITION;
    [[vk::location(1)]] float3 normal      : NORMAL;
    [[vk::location(2)]] float2 uv          : TEXCOORD0;
    [[vk::location(3)]] float4 color       : COLOR;
    [[vk::location(4)]] uint4  boneIndices : BLENDINDICES;
    [[vk::location(5)]] float4 boneWeights : BLENDWEIGHT;
};

struct MeshVertexResult
{
    float4 clipPosition;
    float3 worldPosition;
    float3 worldNormal;
    float4 color;
    float2 uv;
};

// Skinning and transforms. clipPosition uses ModelCB.uWorldViewProj, which the
// renderer sets to world * (camera or shadow) view-projection.
MeshVertexResult KesMeshVertex(MeshVertexInput input)
{
    float4 localPos = float4(input.position, 1.0);
    float3 localNrm = input.normal;
    if (uSkinInfo.x > 0.5)
    {
        float4x4 m0 = uSkinMatrices[min(input.boneIndices.x, 127u)];
        float4x4 m1 = uSkinMatrices[min(input.boneIndices.y, 127u)];
        float4x4 m2 = uSkinMatrices[min(input.boneIndices.z, 127u)];
        float4x4 m3 = uSkinMatrices[min(input.boneIndices.w, 127u)];

        localPos =
            mul(localPos, m0) * input.boneWeights.x +
            mul(localPos, m1) * input.boneWeights.y +
            mul(localPos, m2) * input.boneWeights.z +
            mul(localPos, m3) * input.boneWeights.w;
        localNrm =
            mul(float4(localNrm, 0.0), m0).xyz * input.boneWeights.x +
            mul(float4(localNrm, 0.0), m1).xyz * input.boneWeights.y +
            mul(float4(localNrm, 0.0), m2).xyz * input.boneWeights.z +
            mul(float4(localNrm, 0.0), m3).xyz * input.boneWeights.w;
    }

    MeshVertexResult result;
    result.worldPosition = mul(localPos, uWorld).xyz;
    result.worldNormal = mul(float4(localNrm, 0.0), uWorld).xyz;
    result.clipPosition = mul(localPos, uWorldViewProj);
    result.color = input.color;
    result.uv = input.uv;
    return result;
}

// BRDF (GGX / Smith height-correlated / Schlick)

float KesDistributionGGX(float NoH, float a)
{
    float a2 = a * a;
    float d = (NoH * a2 - NoH) * NoH + 1.0;
    return a2 / (kPi * d * d + 1e-7);
}

float KesVisibilitySmithGGX(float NoV, float NoL, float a)
{
    float a2 = a * a;
    float v = NoL * sqrt(NoV * NoV * (1.0 - a2) + a2);
    float l = NoV * sqrt(NoL * NoL * (1.0 - a2) + a2);
    return 0.5 / (v + l + 1e-7);
}

float3 KesFresnelSchlick(float3 f0, float VoH)
{
    float f = pow(1.0 - VoH, 5.0);
    return f0 + (1.0 - f0) * f;
}

// Split-sum environment BRDF, analytic fit (Karis, "Physically Based Shading on Mobile").
float3 KesEnvironmentBRDF(float3 f0, float roughness, float NoV)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

// World direction -> environment direction (the environment's rotation about +Y).
float3 KesEnvironmentDirection(float3 d)
{
    float c = cos(uEnvironmentParams.w);
    float s = sin(uEnvironmentParams.w);
    return float3(c * d.x - s * d.z, d.y, s * d.x + c * d.z);
}

// Prefiltered environment radiance along world direction `d`.
float3 KesSampleEnvironment(float3 d, float roughness)
{
    float mip = roughness * (uEnvironmentParams.x - 1.0);
    return uEnvironmentMap.SampleLevel(uLinearClampSampler, KesEnvironmentDirection(d), mip).rgb;
}

float3 KesAmbientIrradiance(float3 n)
{
    n = KesEnvironmentDirection(n);
    float3 result = uAmbientSH[0].rgb * 0.282095;
    result += uAmbientSH[1].rgb * (0.488603 * n.y);
    result += uAmbientSH[2].rgb * (0.488603 * n.z);
    result += uAmbientSH[3].rgb * (0.488603 * n.x);
    result += uAmbientSH[4].rgb * (1.092548 * n.x * n.y);
    result += uAmbientSH[5].rgb * (1.092548 * n.y * n.z);
    result += uAmbientSH[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0));
    result += uAmbientSH[7].rgb * (1.092548 * n.x * n.z);
    result += uAmbientSH[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
    return max(result, 0.0);
}

// Shadows: 3x3 hardware PCF taps.

float KesSampleShadowPCF(Texture2DArray<float> map, float2 uv, float slice, float depth, float texel)
{
    float sum = 0.0;
    for (int y = -1; y <= 1; y++)
    {
        for (int x = -1; x <= 1; x++)
            sum += map.SampleCmpLevelZero(uShadowSampler, float3(uv + float2(x, y) * texel, slice), depth);
    }
    return sum / 9.0;
}

// PCF inside one atlas tile: taps are clamped half a texel in from its edges.
float KesSampleShadowTile(float2 uv, float4 rect, float depth, float texel)
{
    float2 lo = rect.zw + texel * 0.5;
    float2 hi = rect.zw + rect.xy - texel * 0.5;
    float2 center = uv * rect.xy + rect.zw;
    float sum = 0.0;
    for (int y = -1; y <= 1; y++)
    {
        for (int x = -1; x <= 1; x++)
            sum += uLocalShadowMap.SampleCmpLevelZero(uShadowSampler, float3(clamp(center + float2(x, y) * texel, lo, hi), 0.0), depth);
    }
    return sum / 9.0;
}

float2 KesShadowUV(float2 ndc)
{
    return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

float KesCascadeShadow(float3 worldPos, float3 geometricNormal)
{
    int count = int(uShadowParams.x);
    float viewDepth = dot(worldPos - uCameraPosition.xyz, uCameraForward.xyz);
    int cascade = count;
    for (int i = 0; i < count; i++)
    {
        if (viewDepth < uCascadeSplits[i])
        {
            cascade = i;
            break;
        }
    }
    if (cascade >= count)
        return 1.0;

    float3 p = worldPos + geometricNormal * (uCascadeTexelSize[cascade] * 1.5);
    float4 clip = mul(float4(p, 1.0), uCascadeViewProj[cascade]);
    float2 uv = KesShadowUV(clip.xy);
    if (any(uv < 0.0) || any(uv > 1.0) || clip.z > 1.0)
        return 1.0;
    return KesSampleShadowPCF(uCascadeShadowMap, uv, float(cascade), clip.z - 0.0005, uShadowParams.y);
}

float KesLocalShadow(GPULight light, float3 worldPos, float3 geometricNormal)
{
    float tile = light.params.z;
    float3 fromLight = worldPos - light.position.xyz;
    if (light.params.x < 1.5)
    {
        // Point light: one slice per cube face, picked by the major axis
        // (+X -X +Y -Y +Z -Z, render_common.cpp).
        float3 a = abs(fromLight);
        float face = a.x >= a.y && a.x >= a.z ? (fromLight.x >= 0.0 ? 0.0 : 1.0)
                   : a.y >= a.z ? (fromLight.y >= 0.0 ? 2.0 : 3.0)
                   : (fromLight.z >= 0.0 ? 4.0 : 5.0);
        tile += face;
    }
    int index = int(tile);
    float4 rect = uLocalShadowRects[index];
    float tileTexel = uShadowParams.z / rect.x; // 1 / tile resolution
    float distanceToLight = length(fromLight);
    float3 p = worldPos + geometricNormal * (distanceToLight * tileTexel * 2.0);
    float4 clip = mul(float4(p, 1.0), uLocalShadowViewProj[index]);
    if (clip.w <= 0.0001)
        return 1.0;
    float3 ndc = clip.xyz / clip.w;
    float2 uv = KesShadowUV(ndc.xy);
    if (any(uv < 0.0) || any(uv > 1.0) || ndc.z > 1.0)
        return 1.0;
    return KesSampleShadowTile(uv, rect, ndc.z - 0.00005, uShadowParams.z);
}

// Normal mapping without vertex tangents: cotangent frame from screen-space
// derivatives (Schueler, "Normal Mapping Without Precomputed Tangents").
float3 KesPerturbNormal(float3 n, float3 worldPos, float2 uv, float3 tangentNormal)
{
    float3 dp1 = ddx(worldPos);
    float3 dp2 = ddy(worldPos);
    float2 duv1 = ddx(uv);
    float2 duv2 = ddy(uv);
    float3 dp2perp = cross(dp2, n);
    float3 dp1perp = cross(n, dp1);
    float3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    float invMax = rsqrt(max(max(dot(t, t), dot(b, b)), 1e-12));
    return normalize(t * (tangentNormal.x * invMax) + b * (tangentNormal.y * invMax) + n * tangentNormal.z);
}

float3 KesApplyFog(float3 color, float3 worldPos)
{
    if (uFogParams.z > 0.5)
    {
        float distanceToCamera = length(worldPos - uCameraPosition.xyz);
        float amount = saturate((distanceToCamera - uFogParams.x) / max(uFogParams.y - uFogParams.x, 0.0001)) * uFogParams.w;
        color = lerp(color, uFogColor.rgb, amount);
    }
    return color;
}

struct SurfaceInput
{
    float3 worldPosition;
    float3 worldNormal;
    float4 vertexColor;
    float2 uv;
    bool frontFace;
};

// Inputs of the lighting model. KesMaterialSurface fills it from the .mat values
// and textures; a material shader can override fields before KesShadeMaterial.
struct KesSurface
{
    float3 baseColor;
    float alpha;
    float3 emissive;
    float3 normal;     // world space
    float metallic;
    float roughness;
    float occlusion;
};

// Tangent-space normal from a normal map's XY. Z is rebuilt, so BC5 (two
// channel) normal maps and RGBA8 ones decode the same way.
float3 KesUnpackNormal(float2 xy)
{
    float2 n = xy * 2.0 - 1.0;
    return float3(n, sqrt(saturate(1.0 - dot(n, n))));
}

float3 KesGeometricNormal(SurfaceInput s)
{
    float3 n = normalize(s.worldNormal);
    return !s.frontFace && KesMaterialHas(kMaterialFlagDoubleSided) ? -n : n;
}

float3 KesTangentNormal(SurfaceInput s, float3 tangentNormal)
{
    return KesPerturbNormal(KesGeometricNormal(s), s.worldPosition, s.uv, normalize(tangentNormal));
}

// Decals (render::GPUDecal): box projections blended into the surface in
// sort order. The base texture's alpha masks every channel.
struct GPUDecal
{
    float4 axis[3];    // world -> box space (-1..1), z = projection
    float4 baseRect;   // atlas uv: xy = scale, zw = offset; x = 0: none
    float4 normalRect;
    float4 maskRect;
    float4 color;      // linear base color, a = opacity
    float4 emissive;   // rgb, w = normal strength
    float4 params;     // x = metallic, y = roughness, z = channels, w = 1 / depth fade
    float4 fade;       // xy = angle fade scale, bias
};

[[vk::binding(5, 0)]] StructuredBuffer<GPUDecal> uDecals : register(t12);

static const uint kDecalChannelBaseColor = 1u;
static const uint kDecalChannelNormal = 2u;
static const uint kDecalChannelSurface = 4u;
static const uint kDecalChannelEmissive = 8u;

uint KesClusterDecalHeader(float3 worldPos)
{
    return uClusterGrid[KesClusterCount() + KesClusterIndex(worldPos)];
}

uint KesClusterDecalIndex(uint header, uint i)
{
    return uClusterGrid[KesClusterCount() * 2u + (header >> 8) + i];
}

// Explicit lod from the uv footprint, clamped inside the tile at that mip so
// neighbouring tiles never bleed in.
float4 KesSampleDecalAtlas(Texture2D<float4> atlas, float4 rect, float2 uv, float2 uvDx, float2 uvDy)
{
    float atlasSize = uDecalParams.z;
    float footprint = max(length(uvDx), length(uvDy)) * rect.x * atlasSize;
    float lod = clamp(log2(max(footprint, 1e-6)), 0.0, uDecalParams.y);
    float margin = 0.5 * exp2(ceil(lod)) / atlasSize;
    float2 p = clamp(uv * rect.xy + rect.zw, rect.zw + margin, rect.zw + rect.xy - margin);
    return atlas.SampleLevel(uLinearClampSampler, p, lod);
}

float3 KesSafeNormalize(float3 v, float3 fallback)
{
    float len2 = dot(v, v);
    return len2 > 1e-8 ? v * rsqrt(len2) : fallback;
}

void KesApplyDecals(SurfaceInput s, inout KesSurface m)
{
    if (uDecalParams.x < 0.5 || uSkinInfo.z > 0.5 || KesMaterialHas(kMaterialFlagTransparent))
        return;
    float3 dpdx = ddx(s.worldPosition);
    float3 dpdy = ddy(s.worldPosition);
    float3 geometricNormal = KesGeometricNormal(s);
    uint header = KesClusterDecalHeader(s.worldPosition);
    uint count = header & 0xFFu;
    for (uint i = 0; i < count; i++)
    {
        GPUDecal d = uDecals[KesClusterDecalIndex(header, i)];
        float4 p = float4(s.worldPosition, 1.0);
        float3 local = float3(dot(d.axis[0], p), dot(d.axis[1], p), dot(d.axis[2], p));
        if (any(abs(local) > 1.0))
            continue;
        float3 forward = normalize(d.axis[2].xyz);
        float alpha = d.color.a * saturate(dot(geometricNormal, -forward) * d.fade.x + d.fade.y) * saturate((1.0 - abs(local.z)) * d.params.w);
        if (alpha <= 0.0)
            continue;

        float2 uv = float2(local.x * 0.5 + 0.5, 0.5 - local.y * 0.5);
        float2 uvDx = float2(dot(d.axis[0].xyz, dpdx), -dot(d.axis[1].xyz, dpdx)) * 0.5;
        float2 uvDy = float2(dot(d.axis[0].xyz, dpdy), -dot(d.axis[1].xyz, dpdy)) * 0.5;
        float3 baseColor = d.color.rgb;
        if (d.baseRect.x > 0.0)
        {
            float4 texel = KesSampleDecalAtlas(uDecalBaseAtlas, d.baseRect, uv, uvDx, uvDy);
            baseColor *= texel.rgb;
            alpha *= texel.a;
        }
        if (alpha <= 0.001)
            continue;

        uint channels = uint(d.params.z + 0.5);
        if ((channels & kDecalChannelBaseColor) != 0u)
            m.baseColor = lerp(m.baseColor, baseColor, alpha);
        if ((channels & kDecalChannelNormal) != 0u)
        {
            float3 tangentNormal = KesUnpackNormal(KesSampleDecalAtlas(uDecalNormalAtlas, d.normalRect, uv, uvDx, uvDy).xy);
            tangentNormal.xy *= d.emissive.w;
            // The decal's x / y axes projected onto the surface.
            float3 n = m.normal;
            float3 t = KesSafeNormalize(d.axis[0].xyz - n * dot(n, d.axis[0].xyz), float3(1.0, 0.0, 0.0));
            float3 b = KesSafeNormalize(d.axis[1].xyz - n * dot(n, d.axis[1].xyz), cross(n, t));
            float3 decalNormal = normalize(t * tangentNormal.x + b * tangentNormal.y + n * tangentNormal.z);
            m.normal = normalize(lerp(m.normal, decalNormal, alpha));
        }
        if ((channels & kDecalChannelSurface) != 0u)
        {
            float metallic = d.params.x;
            float roughness = d.params.y;
            if (d.maskRect.x > 0.0)
            {
                float4 mr = KesSampleDecalAtlas(uDecalMaskAtlas, d.maskRect, uv, uvDx, uvDy);
                roughness *= mr.g;
                metallic *= mr.b;
            }
            m.metallic = lerp(m.metallic, metallic, alpha);
            m.roughness = lerp(m.roughness, roughness, alpha);
        }
        if ((channels & kDecalChannelEmissive) != 0u)
            m.emissive += d.emissive.rgb * alpha;
    }
}

KesSurface KesMaterialSurface(SurfaceInput s)
{
    float4 baseColor = uBaseColor * s.vertexColor;
    if (KesMaterialHas(kMaterialFlagHasBase))
        baseColor *= uBaseTexture.Sample(s.uv);

    KesSurface m;
    m.baseColor = baseColor.rgb;
    m.alpha = baseColor.a;
    m.emissive = uEmissive.rgb;
    if (KesMaterialHas(kMaterialFlagHasEmissive))
        m.emissive *= uEmissiveTexture.Sample(s.uv).rgb;
    m.normal = KesGeometricNormal(s);
    m.metallic = uPbr.x;
    m.roughness = uPbr.y;
    m.occlusion = 1.0;

    if (KesMaterialHas(kMaterialFlagLit))
    {
        if (KesMaterialHas(kMaterialFlagHasNormal))
        {
            float3 tangentNormal = KesUnpackNormal(uNormalTexture.Sample(s.uv).xy);
            tangentNormal.xy *= uPbr.z;
            m.normal = KesTangentNormal(s, tangentNormal);
        }
        if (KesMaterialHas(kMaterialFlagHasMetallicRoughness))
        {
            float4 mr = uMetallicRoughnessTexture.Sample(s.uv);
            m.roughness *= mr.g;
            m.metallic *= mr.b;
        }
        if (KesMaterialHas(kMaterialFlagHasOcclusion))
            m.occlusion = lerp(1.0, uOcclusionTexture.Sample(s.uv).r, uPbr.w);
        KesApplyDecals(s, m);
    }
    return m;
}

// One light's GGX specular + Lambert diffuse, with its shadow.
float3 KesDirectLight(GPULight light, float3 worldPos, float3 geometricNormal, float3 n, float3 v, float NoV, float a,
                      float3 f0, float3 diffuseColor)
{
    float3 l;
    float attenuation = KesLightAttenuation(light, worldPos, l);
    float NoL = dot(n, l);
    if (NoL <= 0.0 || attenuation <= 0.0)
        return float3(0.0, 0.0, 0.0);

    if (uShadowParams.w > 0.5 && light.params.z >= 0.0)
    {
        if (light.params.x < 0.5)
            attenuation *= KesCascadeShadow(worldPos, geometricNormal);
        else
            attenuation *= KesLocalShadow(light, worldPos, geometricNormal);
    }

    float3 h = normalize(v + l);
    float NoH = saturate(dot(n, h));
    float VoH = saturate(dot(v, h));
    float3 f = KesFresnelSchlick(f0, VoH);
    float3 specular = KesDistributionGGX(NoH, a) * KesVisibilitySmithGGX(NoV, NoL, a) * f;
    float3 diffuse = (1.0 - f) * diffuseColor / kPi;
    return (diffuse + specular) * light.color.rgb * (NoL * attenuation);
}

// Direct lights with shadows, image-based ambient, emissive and fog. Returns
// linear HDR color with alpha. Discards below the alpha cutoff.
float4 KesShadeMaterial(SurfaceInput s, KesSurface m)
{
    if (uEmissive.a > 0.0 && m.alpha < uEmissive.a)
        discard;

    if (!KesMaterialHas(kMaterialFlagLit))
        return float4(KesApplyFog(m.baseColor + m.emissive, s.worldPosition), m.alpha);

    float3 geometricNormal = KesGeometricNormal(s);
    float3 n = m.normal;
    float metallic = saturate(m.metallic);
    float roughness = clamp(m.roughness, 0.03, 1.0);
    float occlusion = m.occlusion;

    float3 v = normalize(uCameraPosition.xyz - s.worldPosition);
    float NoV = max(dot(n, v), 1e-4);
    float a = roughness * roughness;
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), m.baseColor, metallic);
    float3 diffuseColor = m.baseColor * (1.0 - metallic);

    float2 screenLighting = KesScreenLighting(s.worldPosition);
    occlusion *= screenLighting.x;
    int contactLight = int(uContactShadowParams.z);

    float3 direct = float3(0.0, 0.0, 0.0);
    int lightCount = int(uLightCounts.x);
    for (int i = 0; i < lightCount; i++)
    {
        float3 light = KesDirectLight(uLights[i], s.worldPosition, geometricNormal, n, v, NoV, a, f0, diffuseColor);
        direct += i == contactLight ? light * screenLighting.y : light;
    }
    if (uClusterParams.w > 0.5)
    {
        uint header = KesClusterHeader(s.worldPosition);
        uint count = header & 0xFFu;
        for (uint ci = 0; ci < count; ci++)
            direct += KesDirectLight(uClusterLights[KesClusterLightIndex(header, ci)], s.worldPosition, geometricNormal, n, v, NoV, a, f0, diffuseColor);
    }

    // Image-based ambient: SH irradiance for diffuse, the prefiltered sky cube for reflections.
    float3 r = reflect(-v, n);
    float3 prefiltered = KesSampleEnvironment(r, roughness) * (occlusion * uEnvironmentParams.y);
    float4 reflection = KesScreenReflection(s.worldPosition);
    float3 specular = lerp(prefiltered, reflection.rgb, reflection.a) * KesEnvironmentBRDF(f0, roughness, NoV);
    float3 ambient = diffuseColor * KesAmbientIrradiance(n) * (occlusion * uEnvironmentParams.y) + specular;

    float3 color = direct + ambient + m.emissive;
    return float4(KesApplyFog(color, s.worldPosition), m.alpha);
}

// Full material as authored in the .mat file.
float4 KesShadeSurface(SurfaceInput s)
{
    return KesShadeMaterial(s, KesMaterialSurface(s));
}

// Diffuse light arriving at a particle (wrapped Lambert so the side facing
// away from a light still picks some of it up, as with thin smoke), without
// shadows except the sun's cascades. Multiply by the particle's albedo.
float3 KesParticleLight(GPULight light, float3 worldPos, float3 n)
{
    float3 l;
    float attenuation = KesLightAttenuation(light, worldPos, l);
    if (attenuation <= 0.0)
        return float3(0.0, 0.0, 0.0);
    if (light.params.x < 0.5 && uShadowParams.w > 0.5 && light.params.z >= 0.0)
        attenuation *= KesCascadeShadow(worldPos, n);
    float wrap = saturate((dot(n, l) + 0.5) / 1.5);
    return light.color.rgb * (wrap * attenuation / kPi);
}

float3 KesParticleLighting(float3 worldPos, float3 normal)
{
    float3 n = normalize(normal);
    float3 result = KesAmbientIrradiance(n) * uEnvironmentParams.y;
    int lightCount = int(uLightCounts.x);
    for (int i = 0; i < lightCount; i++)
        result += KesParticleLight(uLights[i], worldPos, n);
    if (uClusterParams.w > 0.5)
    {
        uint header = KesClusterHeader(worldPos);
        uint count = header & 0xFFu;
        for (uint ci = 0; ci < count; ci++)
            result += KesParticleLight(uClusterLights[KesClusterLightIndex(header, ci)], worldPos, n);
    }
    return result;
}
