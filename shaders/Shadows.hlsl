#include "ShaderTypes.hlsli"

cbuffer CBShadow : register(b2)
{
    float4x4 gLightViewProj;
};

float4 ShadowVS(VSIn vin) : SV_POSITION
{
    return mul(float4(vin.PosL, 1.0f), gLightViewProj);
}
