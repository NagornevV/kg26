#include "GeometryCommon.hlsli"

GeoVSOut CubesVS(InstancedVSIn vin)
{
    GeoVSOut vout;
    float3 posW = vin.PosL * vin.PositionScale.w + vin.PositionScale.xyz;
    vout.PosW = posW;
    vout.PosH = mul(float4(posW, 1.0f), gViewProj);
    vout.NormalW = normalize(vin.NormalL);
    vout.TexC = vin.TexC;
    float3 previousPosW = vin.PosL * vin.PreviousPositionScale.w + vin.PreviousPositionScale.xyz;
    vout.CurrentClip = mul(float4(posW, 1.0f), gCurrentViewProj);
    vout.PreviousClip = mul(float4(previousPosW, 1.0f), gPreviousViewProj);
    return vout;
}

GBufferOut CubesPS(GeoVSOut pin)
{
    GBufferOut gout;
    float4 texColor = gTexture0.Sample(gSampler, pin.TexC);
    float3 normalW = ResolveSurfaceNormal(pin);
    gout.Albedo = float4(texColor.rgb * gDrawColor, texColor.a);
    gout.Normal = float4(normalW * 0.5f + 0.5f, 1.0f);
    gout.Position = float4(pin.PosW, 1.0f);
    gout.Velocity = MotionUV(pin.CurrentClip, pin.PreviousClip);
    return gout;
}
