struct PointLight
{
    float3 Position; float Radius;
    float3 Color;    float Intensity;
};

struct SpotLight
{
    float3 Position;  float Radius;
    float3 Direction; float SpotPower;
    float3 Color;     float Intensity;
};

cbuffer CBFrameLights : register(b1)
{
    float3 gEyePos;        float gPointCount;
    float3 gDirLightDir;   float gSpotCount;
    float3 gDirLightColor; float gPad1;
    PointLight gPoints[16];
    SpotLight  gSpots[4];
    float4x4   gCameraView;
    float4x4   gShadowViewProj[3];
    float4     gCascadeSplits;
    float4     gPostProcess;
};

Texture2D    gTexture0   : register(t0);
Texture2D    gTexture1   : register(t1);
Texture2D    gTexture2   : register(t2);
Texture2DArray<float> gShadowMap : register(t3);
Texture2DArray<float> gMarkedShadowMap : register(t4);
Texture2D gMarkedShadowTexture : register(t5);
SamplerState gSampler    : register(s0);
SamplerComparisonState gShadowSampler : register(s1);

struct LightVSOut
{
    float4 PosH : SV_POSITION;
    float2 TexC : TEXCOORD;
};

LightVSOut LightingVS(uint vertexID : SV_VertexID)
{
    LightVSOut o;

    float2 uv = float2((vertexID >> 1) & 1, vertexID & 1);
    o.TexC = uv;
    o.PosH = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return o;
}

float3 CalcPoint(PointLight l, float3 posW, float3 normalW, float3 viewDir)
{
    float3 toLight = l.Position - posW;
    float dist = length(toLight);
    float3 L = toLight / max(dist, 0.001f);
    float att = saturate(1.0f - dist / l.Radius);
    att *= att;

    float diff = max(dot(normalW, L), 0.0f);
    float3 H = normalize(L + viewDir);
    float spec = pow(max(dot(normalW, H), 0.0f), 32.0f);

    return (diff + 0.25f * spec) * l.Color * l.Intensity * att;
}

float3 CalcSpot(SpotLight l, float3 posW, float3 normalW, float3 viewDir)
{
    float3 toLight = l.Position - posW;
    float dist = length(toLight);
    float3 L = toLight / max(dist, 0.001f);
    float att = saturate(1.0f - dist / l.Radius);
    att *= att;

    float spot = pow(saturate(dot(-L, normalize(l.Direction))), l.SpotPower);
    float diff = max(dot(normalW, L), 0.0f);
    float3 H = normalize(L + viewDir);
    float spec = pow(max(dot(normalW, H), 0.0f), 32.0f);

    return (diff + 0.3f * spec) * l.Color * l.Intensity * att * spot;
}

float CalcShadow(float3 posW, float3 normalW)
{
    float viewDepth = abs(mul(float4(posW, 1.0f), gCameraView).z);
    uint cascade = (viewDepth < gCascadeSplits.x) ? 0
        : ((viewDepth < gCascadeSplits.y) ? 1 : 2);

    float4 shadowPos = mul(float4(posW, 1.0f), gShadowViewProj[cascade]);
    shadowPos.xyz /= max(shadowPos.w, 0.0001f);
    float2 uv = shadowPos.xy * float2(0.5f, -0.5f) + 0.5f;
    if (uv.x <= 0.0f || uv.x >= 1.0f || uv.y <= 0.0f || uv.y >= 1.0f
        || shadowPos.z <= 0.0f || shadowPos.z >= 1.0f)
        return 1.0f;

    float bias = max(0.00035f, 0.0025f * (1.0f - dot(normalW, normalize(-gDirLightDir))));
    float2 texel = 1.0f / 2048.0f;
    float visibility = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
            visibility += gShadowMap.SampleCmpLevelZero(gShadowSampler,
                float3(uv + float2(x, y) * texel, cascade), shadowPos.z - bias);
    }
    return visibility / 9.0f;
}

float CalcMarkedShadow(float3 posW, float3 normalW, out float2 projectedUv)
{
    projectedUv = float2(0.0f, 0.0f);
    float viewDepth = abs(mul(float4(posW, 1.0f), gCameraView).z);
    uint cascade = (viewDepth < gCascadeSplits.x) ? 0
        : ((viewDepth < gCascadeSplits.y) ? 1 : 2);

    float4 shadowPos = mul(float4(posW, 1.0f), gShadowViewProj[cascade]);
    shadowPos.xyz /= max(shadowPos.w, 0.0001f);
    float2 uv = shadowPos.xy * float2(0.5f, -0.5f) + 0.5f;
    if (uv.x <= 0.0f || uv.x >= 1.0f || uv.y <= 0.0f || uv.y >= 1.0f
        || shadowPos.z <= 0.0f || shadowPos.z >= 1.0f)
        return 0.0f;

    float bias = max(0.00035f, 0.0025f * (1.0f - dot(normalW, normalize(-gDirLightDir))));
    float2 texel = 1.0f / 2048.0f;
    float visibility = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
            visibility += gMarkedShadowMap.SampleCmpLevelZero(gShadowSampler,
                float3(uv + float2(x, y) * texel, cascade), shadowPos.z - bias);
    }
    projectedUv = uv;
    return 1.0f - visibility / 9.0f;
}

float4 LightingPS(LightVSOut pin) : SV_Target
{
    float3 albedo = gTexture0.Sample(gSampler, pin.TexC).rgb;
    float3 normalW = normalize(gTexture1.Sample(gSampler, pin.TexC).rgb * 2.0f - 1.0f);
    float3 posW = gTexture2.Sample(gSampler, pin.TexC).xyz;

    float3 finalColor;

    if (length(albedo) < 0.001f)
        finalColor = float3(0.02f, 0.02f, 0.025f);
    else
    {
        float3 viewDir = normalize(gEyePos - posW);
        float3 lighting = 0.08f;

        float3 L = normalize(-gDirLightDir);
        float diff = max(dot(normalW, L), 0.0f);
        float3 H = normalize(L + viewDir);
        float spec = pow(max(dot(normalW, H), 0.0f), 32.0f);
        lighting += (diff + 0.18f * spec) * gDirLightColor * CalcShadow(posW, normalW);

        [loop]
        for (int i = 0; i < (int)gPointCount; ++i)
            lighting += CalcPoint(gPoints[i], posW, normalW, viewDir);

        [loop]
        for (int s = 0; s < (int)gSpotCount; ++s)
            lighting += CalcSpot(gSpots[s], posW, normalW, viewDir);

        finalColor = saturate(albedo * lighting);

        if (gPostProcess.z > 0.5f && normalW.y > 0.75f)
        {
            float2 markedUv;
            float markedShadow = CalcMarkedShadow(posW, normalW, markedUv);
            float3 shadowTexture = gMarkedShadowTexture.Sample(gSampler,
                frac(markedUv * 8.0f)).rgb;

            float3 texturedShadow = shadowTexture * 0.42f;
            finalColor = lerp(finalColor, texturedShadow, markedShadow * 0.96f);
        }
    }

    return float4(finalColor, 1.0f);
}
