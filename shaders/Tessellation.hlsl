#include "GeometryCommon.hlsli"

struct TessControlPoint
{
    float3 PosL    : POSITION;
    float3 NormalL : NORMAL;
    float2 TexC    : TEXCOORD;
};

struct TessFactors
{
    float Edges[4] : SV_TessFactor;
    float Inside[2] : SV_InsideTessFactor;
};

TessControlPoint TessellationVS(VSIn vin)
{
    TessControlPoint output;
    output.PosL = vin.PosL;
    output.NormalL = vin.NormalL;
    output.TexC = vin.TexC;
    return output;
}

float2 ClipToScreen(float4 positionH)
{
    float safeW = max(abs(positionH.w), 0.0001f);
    float2 ndc = positionH.xy / safeW;
    return (ndc * float2(0.5f, -0.5f) + 0.5f) * gRenderTargetSize;
}

float TessellationForScreenEdge(float2 a, float2 b)
{

    const float pixelsPerSegment = 24.0f;
    return clamp(length(b - a) / pixelsPerSegment, 1.0f, gTessellationMaxFactor);
}

TessFactors TessellationPatchConstants(
    InputPatch<TessControlPoint, 4> patch, uint patchId : SV_PrimitiveID)
{
    TessFactors factors;
    float2 p0 = ClipToScreen(mul(mul(float4(patch[0].PosL, 1.0f), gWorld), gViewProj));
    float2 p1 = ClipToScreen(mul(mul(float4(patch[1].PosL, 1.0f), gWorld), gViewProj));
    float2 p2 = ClipToScreen(mul(mul(float4(patch[2].PosL, 1.0f), gWorld), gViewProj));
    float2 p3 = ClipToScreen(mul(mul(float4(patch[3].PosL, 1.0f), gWorld), gViewProj));

    factors.Edges[0] = TessellationForScreenEdge(p0, p2);
    factors.Edges[1] = TessellationForScreenEdge(p0, p1);
    factors.Edges[2] = TessellationForScreenEdge(p1, p3);
    factors.Edges[3] = TessellationForScreenEdge(p2, p3);
    factors.Inside[0] = 0.5f * (factors.Edges[1] + factors.Edges[3]);
    factors.Inside[1] = 0.5f * (factors.Edges[0] + factors.Edges[2]);
    return factors;
}

[domain("quad")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(4)]
[patchconstantfunc("TessellationPatchConstants")]
[maxtessfactor(32.0f)]
TessControlPoint TessellationHS(
    InputPatch<TessControlPoint, 4> patch,
    uint controlPointId : SV_OutputControlPointID,
    uint patchId : SV_PrimitiveID)
{
    return patch[controlPointId];
}

[domain("quad")]
GeoVSOut TessellationDS(
    TessFactors factors,
    const OutputPatch<TessControlPoint, 4> patch,
    float2 domainUV : SV_DomainLocation)
{
    GeoVSOut output;
    float3 bottomPos = lerp(patch[0].PosL, patch[1].PosL, domainUV.x);
    float3 topPos = lerp(patch[2].PosL, patch[3].PosL, domainUV.x);
    float3 posL = lerp(bottomPos, topPos, domainUV.y);
    float3 bottomNormal = lerp(patch[0].NormalL, patch[1].NormalL, domainUV.x);
    float3 topNormal = lerp(patch[2].NormalL, patch[3].NormalL, domainUV.x);
    float3 normalL = normalize(lerp(bottomNormal, topNormal, domainUV.y));
    float2 bottomUV = lerp(patch[0].TexC, patch[1].TexC, domainUV.x);
    float2 topUV = lerp(patch[2].TexC, patch[3].TexC, domainUV.x);
    float2 texC = lerp(bottomUV, topUV, domainUV.y) * gUVScale + gUVOffset;

    float height = gTexture2.SampleLevel(gSampler, texC, 0).r;
    posL += normalL * ((height - 0.5f) * gDisplacementScale);

    float4 posW = mul(float4(posL, 1.0f), gWorld);
    output.PosW = posW.xyz;
    output.PosH = mul(posW, gViewProj);
    output.NormalW = normalize(mul(normalL, (float3x3)gWorld));
    output.TexC = texC;
    output.CurrentClip = mul(posW, gCurrentViewProj);
    output.PreviousClip = mul(mul(float4(posL, 1.0f), gPreviousWorld), gPreviousViewProj);
    return output;
}

GBufferOut TessellationPS(GeoVSOut pin)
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
