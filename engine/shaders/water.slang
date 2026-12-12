// Waves must match the physics formula in collision_world.cpp.
#include "kes_common.slang"

static const float kTwoPi = 6.28318531;
static const float kWaterSurfaceMatch = 0.25;

int WaterSurfaceAt(float2 p, float surfaceY)
{
    int surfaceCount = int(uWaterParams.y);
    for (int i = 0; i < surfaceCount; i++)
    {
        float4 bounds = uWaterSurfaceBounds[i];
        if (abs(uWaterSurfaceParams[i].z - surfaceY) <= kWaterSurfaceMatch &&
            p.x >= bounds.x - 0.05 && p.x <= bounds.z + 0.05 && p.y >= bounds.y - 0.05 && p.y <= bounds.w + 0.05)
            return i;
    }
    return -1;
}

float WaterHeight(float2 p, float surfaceY)
{
    float h = 0.0;
    int surface = WaterSurfaceAt(p, surfaceY);
    if (surface >= 0)
    {
        float4 waves = uWaterSurfaceWaves[surface];
        float4 params = uWaterSurfaceParams[surface];
        float k = kTwoPi / waves.w;
        h += 0.5 * waves.z * sin(k * dot(waves.xy, p) - k * params.x * params.y);
    }

    int rippleCount = int(uWaterParams.x);
    for (int r = 0; r < rippleCount; r++)
    {
        float4 ripple = uWaterRipples[r];
        float4 shape = uWaterRippleShapes[r];
        if (ripple.z < 0.0 || abs(shape.w - surfaceY) > kWaterSurfaceMatch)
            continue;
        float front = shape.y * ripple.z;
        float x = length(p - ripple.xy) - front;
        float width = shape.x * 1.2;
        if (abs(x) > width * 3.0)
            continue;
        float fade = 1.0 - saturate(ripple.z / shape.z);
        float packet = exp(-x * x / (width * width));
        h -= ripple.w * fade * fade * packet * cos(kTwoPi * x / shape.x) / (1.0 + 1.5 * front);
    }
    return h;
}

float2 WaterDetailSlope(float2 p, float t)
{
    float2 slope = float2(0.0, 0.0);
    slope += float2(0.8, 0.6) * cos(dot(p, float2(3.1, 2.3)) + t * 1.7) * 0.6;
    slope += float2(-0.5, 0.9) * cos(dot(p, float2(-4.7, 5.9)) - t * 2.3) * 0.4;
    slope += float2(0.95, -0.3) * cos(dot(p, float2(9.3, -2.9)) + t * 3.1) * 0.25;
    return slope * 0.06;
}

float CausticLayer(float2 p, float t)
{
    float2 q = p;
    for (int i = 0; i < 3; i++)
        q += 0.45 * float2(sin(q.y * 1.3 + t + float(i) * 1.7), sin(q.x * 1.1 - t * 0.9 + float(i) * 2.3));
    float a = 1.0 - abs(sin(q.x * 2.0));
    float b = 1.0 - abs(sin(q.y * 2.0));
    return pow(a, 10.0) + pow(b, 10.0);
}

float Caustics(float2 p, float t)
{
    return saturate(CausticLayer(p, t) * CausticLayer(p * 1.37 + 4.1, t * 1.21) * 2.5);
}

float2 RefractionPixelSize()
{
    return uScreenParams.xy;
}

float RefractionDepthAt(float2 uv)
{
    int2 size = int2(RefractionPixelSize());
    int2 p = clamp(int2(uv * RefractionPixelSize()), int2(0, 0), size - 1);
    return uRefractionDepth.Load(int3(p, 0));
}

float RefractionViewDepth(float rawDepth)
{
    return rawDepth >= 1.0 ? 1e6 : KesLinearDepth(rawDepth);
}

struct VSOutput
{
    float4 position      : SV_Position;
    float3 worldPosition : TEXCOORD1;
    float3 worldNormal   : NORMAL;
    float4 color         : COLOR0;
    float2 uv            : TEXCOORD0;
    float  surfaceY      : TEXCOORD2;
};

[shader("vertex")]
VSOutput vsMain(MeshVertexInput input)
{
    MeshVertexResult v = KesMeshVertex(input);
    bool top = normalize(v.worldNormal).y > 0.5;
    float h = top ? WaterHeight(v.worldPosition.xz, v.worldPosition.y) : 0.0;

    // Water objects are placed without rotation or scale, so local and world heights match.
    VSOutput o;
    o.position = mul(float4(input.position + float3(0.0, h, 0.0), 1.0), uWorldViewProj);
    o.worldPosition = v.worldPosition + float3(0.0, h, 0.0);
    o.worldNormal = v.worldNormal;
    o.color = v.color;
    o.uv = v.uv;
    o.surfaceY = top ? v.worldPosition.y : -1e9;
    return o;
}

[shader("fragment")]
float4 psMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    float3 normal = normalize(input.worldNormal);
    float foam = 0.0;
    if (input.surfaceY > -1e8)
    {
        const float e = 0.04;
        float2 p = input.worldPosition.xz;
        float dx = WaterHeight(p + float2(e, 0.0), input.surfaceY) - WaterHeight(p - float2(e, 0.0), input.surfaceY);
        float dz = WaterHeight(p + float2(0.0, e), input.surfaceY) - WaterHeight(p - float2(0.0, e), input.surfaceY);
        float2 slope = float2(dx, dz) / (2.0 * e);
        foam = saturate(length(slope) * 2.5 - 0.6);
        slope += WaterDetailSlope(p, KesTime());
        normal = normalize(float3(-slope.x, 1.0, -slope.y));
    }

    SurfaceInput s;
    s.worldPosition = input.worldPosition;
    s.worldNormal = normal;
    s.vertexColor = input.color;
    s.uv = input.uv;
    s.frontFace = isFrontFace;

    KesSurface m = KesMaterialSurface(s);
    float3 v = normalize(uCameraPosition.xyz - s.worldPosition);
    float3 foamColor = float3(0.85, 0.9, 0.92);
    bool top = input.surfaceY > -1e8;

    if (top && isFrontFace && uWaterParams.z > 0.5 && uCameraPosition.y > input.surfaceY)
    {
        int surface = WaterSurfaceAt(input.worldPosition.xz, input.surfaceY);
        float4 look = surface >= 0 ? uWaterSurfaceLook[surface] : float4(1.0, 10.0, 1.0, 1.0);
        bool haveDepth = uWaterParams.w > 0.5;
        float waterDepth = KesViewDepth(s.worldPosition);
        float2 uv0 = input.position.xy / RefractionPixelSize();
        float thickness0 = haveDepth ? RefractionViewDepth(RefractionDepthAt(uv0)) - waterDepth : 1e3;

        float3 bend = float3(normal.x, 0.0, normal.z) * (0.35 * look.x * saturate(thickness0 * 1.5));
        float2 uv1 = uv0 + KesScreenUV(s.worldPosition + bend) - KesScreenUV(s.worldPosition);
        float raw1 = haveDepth ? RefractionDepthAt(uv1) : 1.0;
        if (haveDepth && RefractionViewDepth(raw1) < waterDepth)
        {
            uv1 = uv0;
            raw1 = RefractionDepthAt(uv0);
        }
        float3 below = uRefractionColor.SampleLevel(uLinearClampSampler, uv1, 0.0).rgb;
        float thickness = haveDepth ? max(RefractionViewDepth(raw1) - waterDepth, 0.0) : look.y * 0.5;
        float path = thickness / max(dot(-v, uCameraForward.xyz), 0.2);

        if (haveDepth && raw1 < 1.0)
        {
            float3 bottom = KesWorldPositionFromDepth(uv1, raw1);
            float bottomDepth = input.surfaceY - bottom.y;
            float caustic = Caustics(bottom.xz * 0.9, KesTime() * 0.6);
            // Up-facing surfaces only; normal from depth.
            float3 bottomNormal = normalize(cross(ddy(bottom), ddx(bottom)));
            caustic *= smoothstep(0.6, 0.9, abs(bottomNormal.y));
            below *= 1.0 + caustic * look.z * 3.5 * saturate(bottomDepth * 3.0) * exp(-bottomDepth * 0.2);
        }

        float3 extinction = (2.3 / max(look.y, 0.05)) * float3(1.3, 0.8, 0.6);
        float3 transmit = exp(-path * extinction);

        float shore = haveDepth ? (1.0 - saturate(thickness0 / 0.35)) * look.w : 0.0;
        float2 p = s.worldPosition.xz;
        shore *= saturate(0.55 + 0.45 * sin(dot(p, float2(6.3, 4.1)) + KesTime() * 1.8 + thickness0 * 25.0));
        foam = saturate(max(foam, shore));

        m.baseColor = lerp(m.baseColor * (1.0 - transmit), foamColor, foam);
        m.roughness = lerp(m.roughness, 0.6, foam);
        m.alpha = 1.0;
        float NoV = saturate(dot(m.normal, v));
        float fresnel = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
        float4 shaded = KesShadeMaterial(s, m);
        shaded.rgb += below * transmit * (1.0 - fresnel) * (1.0 - foam);
        return float4(shaded.rgb, 1.0);
    }

    float2 towardViewer = v.xz / max(length(v.xz), 1e-4);
    float facing = top ? dot(normal.xz, towardViewer) : 0.0;
    m.baseColor *= clamp(1.0 + 4.0 * facing, 0.35, 2.5);
    m.alpha = saturate(m.alpha + abs(facing) * 0.6);

    m.baseColor = lerp(m.baseColor, foamColor, foam);
    m.roughness = lerp(m.roughness, 0.6, foam);

    float fresnel = pow(1.0 - saturate(abs(dot(m.normal, v))), 5.0);
    m.alpha = saturate(lerp(m.alpha, 1.0, max(fresnel, foam)));
    return KesShadeMaterial(s, m);
}
