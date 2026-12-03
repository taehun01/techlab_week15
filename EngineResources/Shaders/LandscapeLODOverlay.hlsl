#pragma pack_matrix(row_major)
#include "VertexFactory.hlsli"

// Same object layout and position calculation as UberLit's terrain draw.
cbuffer PerObject : register(b0)
{
    matrix World;
    matrix View;
    matrix Projection;
    matrix NormalMatrix;
    float4 ShadowFlags;
};

cbuffer LODParams : register(b2)
{
    float4 BaseColor;
    float4 LODColor;
    float4 SurfaceParams;
    float4 UVTransform;
    float4 SpecularColorShininess;
};

Texture2D ColorTexture : register(t0);
SamplerState ColorSampler : register(s0);

struct VS_OUT
{
    float4 Position : SV_POSITION;
    float2 UV : TEXCOORD0;
};

VS_OUT mainVS(FVertexFactoryInput Input)
{
    VS_OUT Output;
    const FVFIntermediates VF = VF_GetIntermediates(Input, World, NormalMatrix);
    float4 WorldPosition = float4(VF.WorldPosition, 1.0f);
    float4 ViewPosition = mul(WorldPosition, View);
    Output.Position = mul(ViewPosition, Projection);
    Output.UV = VF.UV * UVTransform.zw + UVTransform.xy;
    return Output;
}

float4 mainPS(VS_OUT Input) : SV_Target0
{
    // Preserve holes in masked terrain materials.
    if (SurfaceParams.y >= 0.0f)
    {
        float MaskAlpha = BaseColor.a;
        if (SurfaceParams.z > 0.5f)
            MaskAlpha *= ColorTexture.Sample(ColorSampler, Input.UV).a;
        clip(MaskAlpha - SurfaceParams.y);
    }
    return float4(LODColor.rgb, 1.0f);
}
