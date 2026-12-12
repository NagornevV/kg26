#include "ShaderTypes.hlsli"

cbuffer CBObserver : register(b5)
{
    float4x4 gObserverViewProj;
    float4 gObserverColor;
};

float4 ObserverVS(VSIn input) : SV_POSITION
{
    return mul(float4(input.PosL, 1.0f), gObserverViewProj);
}

float4 ObserverInstancesVS(InstancedVSIn input) : SV_POSITION
{
    float3 positionW = input.PosL * input.PositionScale.w + input.PositionScale.xyz;
    return mul(float4(positionW, 1.0f), gObserverViewProj);
}

float4 ObserverPS() : SV_Target
{
    return gObserverColor;
}
