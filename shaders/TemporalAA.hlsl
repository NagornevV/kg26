Texture2D<float4> gCurrent : register(t0);
Texture2D<float4> gHistory : register(t1);
Texture2D<float2> gVelocity : register(t2);
SamplerState gLinearClamp : register(s0);

cbuffer CBTemporal : register(b0)
{
    float4 gSampling;
    uint gEnabled;
    uint gClampHistory;
    uint gReproject;
    uint gShowVelocity;
    uint gGamma;
    uint gVignette;
    uint2 gPadding;
};

struct TemporalVertex
{
    float4 Position : SV_POSITION;
    float2 UV : TEXCOORD;
};

TemporalVertex TemporalVS(uint id : SV_VertexID)
{
    TemporalVertex output;
    output.UV = float2((id >> 1) & 1, id & 1);
    output.Position = float4(output.UV * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}

float4 ResolvePS(TemporalVertex pin) : SV_Target
{
    int2 pixel = int2(pin.Position.xy);
    float3 current = gCurrent.Load(int3(pixel, 0)).rgb;
    if (gEnabled == 0 || gSampling.w == 0.0f)
        return float4(current, 1.0f);

    float2 velocity = gVelocity.Load(int3(pixel, 0));
    float2 historyUV = pin.UV - (gReproject != 0 ? velocity : float2(0.0f, 0.0f));
    if (any(historyUV < 0.0f) || any(historyUV > 1.0f) || !all(isfinite(historyUV)))
        return float4(current, 1.0f);

    float3 history = gHistory.SampleLevel(gLinearClamp, historyUV, 0).rgb;
    if (gClampHistory != 0)
    {
        uint width, height;
        gCurrent.GetDimensions(width, height);
        float3 minimumColor = current;
        float3 maximumColor = current;
        [unroll]
        for (int y = -1; y <= 1; ++y)
            [unroll]
            for (int x = -1; x <= 1; ++x)
            {
                int2 neighbor = clamp(pixel + int2(x, y), int2(0, 0), int2(width - 1, height - 1));
                float3 color = gCurrent.Load(int3(neighbor, 0)).rgb;
                minimumColor = min(minimumColor, color);
                maximumColor = max(maximumColor, color);
            }
        history = clamp(history, minimumColor, maximumColor);
    }
    return float4(lerp(history, current, gSampling.z), 1.0f);
}

float4 PresentPS(TemporalVertex pin) : SV_Target
{
    int2 pixel = int2(pin.Position.xy);
    if (gShowVelocity != 0)
    {
        float2 motionPixels = gVelocity.Load(int3(pixel, 0)) / gSampling.xy;
        return float4(saturate(0.5f + motionPixels.x / 16.0f),
            saturate(0.5f + motionPixels.y / 16.0f), 0.5f, 1.0f);
    }
    float3 color = gCurrent.Load(int3(pixel, 0)).rgb;
    if (gGamma != 0)
        color = pow(saturate(color), 1.0f / 2.2f);
    if (gVignette != 0)
    {
        float2 offset = (pin.UV - 0.5f) * float2(1.55f, 1.0f);
        color *= 1.0f - smoothstep(0.20f, 1.15f, dot(offset, offset)) * 0.45f;
    }
    return float4(color, 1.0f);
}
