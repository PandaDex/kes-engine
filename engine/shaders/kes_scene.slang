// Layout: render::SceneCBData (engine/render_common.h).

#pragma once

static const int kMaxDirectionalLights = 4;
static const int kMaxCascades = 4;
static const int kMaxShadowTiles = 128;
static const float kPi = 3.14159265;

struct GPULight
{
    float4 position;
    float4 color;
    float4 direction;
    float4 params;
};

[[vk::binding(0, 0)]]
cbuffer SceneCB : register(b0)
{
    row_major float4x4 uViewProj;
    float4 uCameraPosition;
    float4 uCameraForward;
    float4 uAmbientSH[9];
    float4 uEnvironmentParams;
    float4 uLightCounts;
    GPULight uLights[kMaxDirectionalLights];
    float4 uFogColor;
    float4 uFogParams;
    row_major float4x4 uCascadeViewProj[kMaxCascades];
    float4 uCascadeSplits;
    float4 uCascadeTexelSize;
    float4 uShadowParams;
    row_major float4x4 uLocalShadowViewProj[kMaxShadowTiles];
    float4 uLocalShadowRects[kMaxShadowTiles];
    float4 uClusterParams;
    float4 uClusterDepth;
    row_major float4x4 uInvViewProj;
    float4 uScreenParams;
    float4 uDepthParams;
    float4 uSsaoParams;
    float4 uContactShadowParams;
    row_major float4x4 uPrevViewProj;
    float4 uSsrParams;
    float4 uDofParams;
    float4 uTaaParams;
    float4 uMotionBlurParams;
    float4 uDecalParams;
    float4 uWaterParams;
    float4 uWaterRipples[64];
    float4 uWaterRippleShapes[64];
    float4 uWaterSurfaceBounds[4];
    float4 uWaterSurfaceWaves[4];
    float4 uWaterSurfaceParams[4];
    float4 uWaterSurfaceLook[4];
};

bool KesScreenReflectionsEnabled()
{
    return uSsrParams.z > 0.5;
}

bool KesScreenAOEnabled()
{
    return uSsaoParams.z > 0.5;
}

bool KesContactShadowsEnabled()
{
    return uSsaoParams.w > 0.5;
}

// Render target uv of a world position (top-left origin in every backend).
float2 KesScreenUV(float3 worldPos)
{
    float4 clip = mul(float4(worldPos, 1.0), uViewProj);
    float2 ndc = clip.xy / max(clip.w, 1e-6);
    return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

// Hardware depth (0-1, LH, not reversed) to view distance along the camera forward.
float KesLinearDepth(float depth)
{
    float n = uDepthParams.x;
    float f = uDepthParams.y;
    return n * f / (f - depth * (f - n));
}

float3 KesWorldPositionFromDepth(float2 uv, float depth)
{
    float4 ndc = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    float4 world = mul(ndc, uInvViewProj);
    return world.xyz / world.w;
}

float KesViewDepth(float3 worldPos)
{
    return dot(worldPos - uCameraPosition.xyz, uCameraForward.xyz);
}


