#ifndef SHADER_TYPES_HLSLI
#define SHADER_TYPES_HLSLI

struct VSIn
{
    float3 PosL    : POSITION;
    float3 NormalL : NORMAL;
    float2 TexC    : TEXCOORD;
};

struct GeoVSOut
{
    float4 PosH    : SV_POSITION;
    float3 PosW    : POSITION;
    float3 NormalW : NORMAL;
    float2 TexC    : TEXCOORD;
    float4 CurrentClip : TEXCOORD1;
    float4 PreviousClip : TEXCOORD2;
};

struct GBufferOut
{
    float4 Albedo   : SV_Target0;
    float4 Normal   : SV_Target1;
    float4 Position : SV_Target2;
    float2 Velocity : SV_Target3;
};

struct InstancedVSIn
{
    float3 PosL          : POSITION;
    float3 NormalL       : NORMAL;
    float2 TexC          : TEXCOORD;
    float4 PositionScale : INSTANCE_DATA;
    float4 PreviousPositionScale : PREV_INSTANCE_DATA;
};

float2 MotionUV(float4 currentClip, float4 previousClip)
{
    if (currentClip.w <= 0.0001f || previousClip.w <= 0.0001f)
        return float2(2.0f, 2.0f);
    float2 currentNDC = currentClip.xy / currentClip.w;
    float2 previousNDC = previousClip.xy / previousClip.w;
    return (currentNDC - previousNDC) * float2(0.5f, -0.5f);
}

#endif
