#include "GeometryCommon.hlsli"

GeoVSOut TerrainVS(VSIn vin)
{
    return TransformGeometryVertex(vin);
}

GBufferOut TerrainPS(GeoVSOut pin)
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
