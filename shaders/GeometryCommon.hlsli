#ifndef GEOMETRY_COMMON_HLSLI
#define GEOMETRY_COMMON_HLSLI

#include "ShaderTypes.hlsli"
#include "ObjectConstants.hlsli"

cbuffer CBDrawColor : register(b6)
{
    float3 gDrawColor;
};

Texture2D    gTexture0   : register(t0);
Texture2D    gTexture1   : register(t1);
Texture2D    gTexture2   : register(t2);
SamplerState gSampler    : register(s0);

GeoVSOut TransformGeometryVertex(VSIn vin)
{
    GeoVSOut vout;
    float4 posW  = mul(float4(vin.PosL, 1.0f), gWorld);
    vout.PosW    = posW.xyz;
    vout.PosH    = mul(posW, gViewProj);
    vout.NormalW = normalize(mul(vin.NormalL, (float3x3)gWorld));
    vout.TexC    = vin.TexC * gUVScale + gUVOffset;
    vout.CurrentClip = mul(posW, gCurrentViewProj);
    vout.PreviousClip = mul(mul(float4(vin.PosL, 1.0f), gPreviousWorld), gPreviousViewProj);
    return vout;
}

float3 ResolveSurfaceNormal(GeoVSOut pin)
{
    float3 normalW = normalize(pin.NormalW);

    if (gUseNormalMap > 0.5f)
    {
        float3 posDx = ddx(pin.PosW);
        float3 posDy = ddy(pin.PosW);
        float2 uvDx = ddx(pin.TexC);
        float2 uvDy = ddy(pin.TexC);
        float uvDeterminant = uvDx.x * uvDy.y - uvDx.y * uvDy.x;

        if (abs(uvDeterminant) > 0.000001f)
        {
            float3 tangent = normalize(posDx * uvDy.y - posDy * uvDx.y);
            float3 bitangent = normalize(-posDx * uvDy.x + posDy * uvDx.x);
            float3 normalT = normalize(gTexture1.Sample(gSampler, pin.TexC).xyz * 2.0f - 1.0f);
            normalW = normalize(tangent * normalT.x + bitangent * normalT.y + normalW * normalT.z);
        }
    }
    return normalW;
}

#endif
