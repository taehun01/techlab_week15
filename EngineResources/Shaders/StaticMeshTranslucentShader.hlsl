#pragma pack_matrix(row_major)
#include "VertexFactory.hlsli"
#include "PhotoStyle.hlsli"

cbuffer Viewconstants : register(b0)
{
    matrix VP;
};

cbuffer Worldconstants : register(b2)
{
    matrix World;
};

cbuffer MaterialParams : register(b1)
{
    float4 BaseColor;
    float2 UVOffset;
    float2 TextureFlags; // x: 컬러 텍스처 사용 여부, y: 사진 스타일
};

cbuffer TranslucentFogConstants : register(b3)
{
    float4x4 FogInverseViewProjection;
    float4 FogCameraPosition;
    float4 FogColor;
    float4 FogDensityHeight;
    float4 FogDistanceViewport;
};

struct PS_INPUT
{
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
    float2 uv : TEXCOORD0;
    float3 worldPosition : TEXCOORD1;
};

Texture2D g_txColor : register(t0);
SamplerState g_Sample : register(s0);

float FogTransmittance(float3 Position)
{
    if (FogDensityHeight.x <= 0.0f || FogDistanceViewport.x <= 0.0f)
        return 1.0f;

    float3 Ray = Position - FogCameraPosition.xyz;
    float Distance = length(Ray);
    float Start = FogDensityHeight.w;
    if (Distance <= Start ||
        (FogDistanceViewport.y > 0.0f && Distance > FogDistanceViewport.y))
        return 1.0f;

    float Length = Distance - Start;
    float StartHeight = FogCameraPosition.z + Ray.z * (Start / Distance);
    float Falloff = FogDensityHeight.y;
    float A = abs(Falloff * (Position.z - StartHeight));
    float HeightExponent = -Falloff *
        (min(StartHeight, Position.z) - FogDensityHeight.z);
    float G;
    if (A < 0.01f)
        G = 1.0f - A * 0.5f + A * A / 6.0f;
    else
        G = (1.0f - exp(-A)) / A;
    float LogTau = log(FogDensityHeight.x) + log(Length) +
        HeightExponent + log(G);
    if (!isfinite(LogTau))
        return 1.0f;

    float T = LogTau >= 4.382026635f ? 0.0f
            : LogTau <= -80.0f ? 1.0f
            : exp(-exp(LogTau));
    return max(saturate(T), 1.0f - FogDistanceViewport.x);
}

// 노멀은 PS가 쓰지 않으므로 NormalMatrix 자리에 World를 넘긴다
PS_INPUT mainVS(FVertexFactoryInput input)
{
    PS_INPUT output;
    const FVFIntermediates VF = VF_GetIntermediates(input, World, World);

    float4 WorldPosition = float4(VF.WorldPosition, 1.0f);
    output.position = mul(WorldPosition, VP);
    output.color = VF.Color;
    output.uv = VF.UV;
    output.normal = VF.WorldNormal;
    output.worldPosition = WorldPosition.xyz;
    return output;
}

float4 mainPS(PS_INPUT input) : SV_TARGET
{
    uint Style = (uint)TextureFlags.y;
    float4 texColor = TextureFlags.x > 0.5f
        ? g_txColor.Sample(g_Sample, input.uv + UVOffset)
        : float4(1.0f, 1.0f, 1.0f, 1.0f);
    float PixelCellSize = PhotoStylePixelCellSizeForHeight(
        FogDistanceViewport.w > 1.0e-6f ? (1.0f / FogDistanceViewport.w) : 768.0f);
    if (Style == 4 && TextureFlags.x > 0.5f)
    {
        float2 Cell = (floor(input.position.xy / PixelCellSize) + 0.5f) * PixelCellSize;
        float2 Offset = Cell - input.position.xy;
        float2 Dx = ddx(input.uv);
        float2 Dy = ddy(input.uv);
        float2 CellUV = input.uv + UVOffset + Offset.x * Dx + Offset.y * Dy;
        texColor.rgb = g_txColor.SampleGrad(g_Sample, CellUV, Dx, Dy).rgb;
    }
#if VF_MESH_PARTICLE
    // 파티클 Color/Alpha 모듈 값이 인스턴스 색으로 들어온다
    texColor *= input.color * BaseColor;
#else
    texColor *= BaseColor;
#endif
    float Luma = dot(texColor.rgb, PhotoStyleLumaWeights);
    if (Style == 1)
        texColor.rgb = PhotoStyleApplyGrayscale(texColor.rgb, input.position.xy, true);
    else if (Style == 2)
        texColor.rgb = PhotoStyleApplyPainterlyTone(texColor.rgb, Luma, input.position.xy * 0.85f, true);
    else if (Style == 3)
    {
        float Hatch = 1.0f - smoothstep(0.07f, 0.18f, abs(frac((input.position.x + input.position.y) / 7.0f) - 0.5f));
        texColor.rgb = lerp(PhotoStyleSketchPaperColor(input.position.xy), PhotoSketchGraphite, Hatch * (1.0f - smoothstep(0.64f, 0.76f, Luma)));
    }
    else if (Style == 4)
    {
        int2 PixelCell = int2(floor(input.position.xy / PixelCellSize));
        texColor.rgb = PhotoStyleApplyPixelArt(texColor.rgb, PixelCell, true);
    }
    texColor.a *= FogTransmittance(input.worldPosition);
    return texColor;
}
