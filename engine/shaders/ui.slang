// Vertices in backbuffer pixels, premultiplied alpha.

struct UiConstants
{
    // The renderer bakes the backend's Y direction in, so the shader is the same everywhere.
    float4 scaleOffset;
};

[[vk::push_constant]]
ConstantBuffer<UiConstants> uUi;

// Untextured geometry samples a 1x1 white texture.
[[vk::binding(0, 0)]]
Sampler2D uUiTexture : register(t0);

struct UiVertexInput
{
    [[vk::location(0)]] float2 position : POSITION;
    [[vk::location(1)]] float4 color    : COLOR;
    [[vk::location(2)]] float2 uv       : TEXCOORD0;
};

struct UiVSOut
{
    float4 position : SV_Position;
    float4 color    : COLOR0;
    float2 uv       : TEXCOORD0;
};

[shader("vertex")]
UiVSOut vsMain(UiVertexInput input)
{
    UiVSOut o;
    o.position = float4(input.position * uUi.scaleOffset.xy + uUi.scaleOffset.zw, 0.0, 1.0);
    o.color = input.color;
    o.uv = input.uv;
    return o;
}

[shader("fragment")]
float4 psMain(UiVSOut input) : SV_Target
{
    return input.color * uUiTexture.Sample(input.uv);
}
