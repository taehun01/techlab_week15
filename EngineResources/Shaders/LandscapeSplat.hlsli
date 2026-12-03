#ifndef LANDSCAPE_SPLAT_HLSLI
#define LANDSCAPE_SPLAT_HLSLI

// LandscapeSplat.h의 슬롯 및 FLandscapeSplatParameters와 같아야 한다.
Texture2D<float4> LandscapeSplatMap : register(t17);
Texture2D LandscapeLayerDiffuse[4] : register(t18); // t18~t21
Texture2D LandscapeLayerNormal[4] : register(t22);  // t22~t25

SamplerState LandscapeSplatSampler : register(s4); // Clamp
SamplerState LandscapeLayerSampler : register(s5); // Wrap

cbuffer LandscapeSplatParameters : register(b13)
{
    float LandscapeTileScale;
    uint bLandscapeSplatEnabled;
    uint bLandscapeFlipSplatV;
    uint LandscapeSplatPadding;
    float4 LandscapeLayerBaseColor[4];
    float4 LandscapeLayerSpecularShininess[4];
    float4 LandscapeLayerNormalParams[4];
};

// 가중치의 합을 1로 맞춘다. 칠해지지 않은 곳은 0번 레이어를 쓴다.
float4 GetLandscapeLayerWeights(float2 SplatUV)
{
    if (bLandscapeFlipSplatV)
        SplatUV.y = 1.0f - SplatUV.y;
    float4 Weights = LandscapeSplatMap.Sample(LandscapeSplatSampler, SplatUV);
    float Sum = dot(Weights, 1.0f);
    return Sum > 1.0e-4f ? Weights / Sum : float4(1.0f, 0.0f, 0.0f, 0.0f);
}

// Z-up이므로 월드 XY 평면에 타일링한다.
float2 GetLandscapeTiledUV(float3 WorldPosition)
{
    return WorldPosition.xy * LandscapeTileScale;
}

// 반환값은 선형 색상이다. 레이어를 각각 선형으로 바꾼 뒤 섞는다.
float3 BlendLandscapeDiffuse(float2 SplatUV, float3 WorldPosition)
{
    const float4 Weights = GetLandscapeLayerWeights(SplatUV);
    const float2 TiledUV = GetLandscapeTiledUV(WorldPosition);
    float3 Result = 0.0f;
    [unroll]
    for (uint Layer = 0; Layer < 4; ++Layer)
    {
        float3 Color = LandscapeLayerDiffuse[Layer].Sample(LandscapeLayerSampler, TiledUV).rgb;
        Result += Weights[Layer] * pow(max(Color, 0.0f), 2.2f) * LandscapeLayerBaseColor[Layer].rgb;
    }
    return Result;
}

// 반환값은 탄젠트 공간 노멀이다. Z를 복원하므로 RGB와 BC5_UNORM 노멀맵을 함께 쓸 수 있다.
float3 BlendLandscapeNormal(float2 SplatUV, float3 WorldPosition)
{
    const float4 Weights = GetLandscapeLayerWeights(SplatUV);
    const float2 TiledUV = GetLandscapeTiledUV(WorldPosition);
    float3 Result = 0.0f;
    [unroll]
    for (uint Layer = 0; Layer < 4; ++Layer)
    {
        float2 XY = LandscapeLayerNormal[Layer].Sample(LandscapeLayerSampler, TiledUV).xy;
        if (LandscapeLayerNormalParams[Layer].y < 0.5f)
            XY = XY * 2.0f - 1.0f;
        XY.y *= LandscapeLayerNormalParams[Layer].x;
        Result += Weights[Layer] * float3(XY, sqrt(saturate(1.0f - dot(XY, XY))));
    }
    // 모든 Z가 0이어도 0벡터를 정규화하지 않게 한다.
    return normalize(Result + float3(0.0f, 0.0f, 1.0e-4f));
}

// rgb: SpecularColor, w: Shininess
float4 BlendLandscapeSpecular(float2 SplatUV)
{
    const float4 Weights = GetLandscapeLayerWeights(SplatUV);
    return mul(Weights, float4x4(
        LandscapeLayerSpecularShininess[0], LandscapeLayerSpecularShininess[1],
        LandscapeLayerSpecularShininess[2], LandscapeLayerSpecularShininess[3]));
}

#endif