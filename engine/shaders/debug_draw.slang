// World-space debug / editor geometry (IRenderer::RenderDebug), drawn on the
// backbuffer after the tonemap so colors are exact. Occlusion is tested in the
// shader against the depth prepass; hidden parts are faded by occludedAlpha.

struct DebugConstants
{
    row_major float4x4 viewProj; // the scene camera's, without TAA jitter
    float4 viewport; // backbuffer pixels: xy = scene image origin, zw = its size
    // x, y: ndc z = x + y / viewZ. z: 1 when the depth texture holds the scene.
    // w: alpha multiplier for occluded fragments.
    float4 depthParams;
    float4 depthSize; // xy = depth texture size in texels
};

[[vk::push_constant]]
ConstantBuffer<DebugConstants> uDebug; // b0 on D3D

// Set 0 binding 0 on Vulkan, t0 on D3D: the depth prepass (or white when there is none). Read with Load only.
[[vk::binding(0, 0)]]
Texture2D<float> uSceneDepth : register(t0);

struct DebugVertexInput
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float4 color    : COLOR;
};

struct DebugVSOut
{
    float4 position : SV_Position;
    float4 color    : COLOR0;
    float viewZ     : TEXCOORD0;
};

[shader("vertex")]
DebugVSOut vsMain(DebugVertexInput input)
{
    DebugVSOut o;
    o.position = mul(float4(input.position, 1.0), uDebug.viewProj);
    o.viewZ = o.position.w;
    o.color = input.color;
    return o;
}

[shader("fragment")]
float4 psMain(DebugVSOut input) : SV_Target
{
    float4 color = input.color;
    if (uDebug.depthParams.z > 0.5)
    {
        const float2 local = (input.position.xy - uDebug.viewport.xy) / uDebug.viewport.zw;
        const int2 texel = clamp(int2(local * uDebug.depthSize.xy), int2(0, 0), int2(uDebug.depthSize.xy) - 1);
        const float depth = uSceneDepth.Load(int3(texel, 0));
        if (depth < 1.0)
        {
            const float sceneZ = uDebug.depthParams.y / (depth - uDebug.depthParams.x);
            // Relative bias: lines lying on a surface stay visible at any distance.
            if (input.viewZ > sceneZ * 1.002 + 0.002)
                color.a *= uDebug.depthParams.w;
        }
    }
    if (color.a <= 0.0)
        discard;
    return float4(color.rgb * color.a, color.a); // premultiplied, like the UI pass
}
