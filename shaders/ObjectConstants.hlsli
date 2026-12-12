#ifndef OBJECT_CONSTANTS_HLSLI
#define OBJECT_CONSTANTS_HLSLI

cbuffer CBPerObject : register(b0)
{
    float4x4 gWorld;
    float4x4 gViewProj;
    float3   gObjectColor; float gPad0;
    float2   gUVScale;
    float2   gUVOffset;
    float    gTessellationMaxFactor;
    float3   gTessellationPadding;
    float    gUseNormalMap;
    float    gDisplacementScale;
    float2   gRenderTargetSize;
    float4x4 gPreviousWorld;
    float4x4 gCurrentViewProj;
    float4x4 gPreviousViewProj;
};

#endif
