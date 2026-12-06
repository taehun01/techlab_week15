#pragma pack_matrix(row_major)

#include "LightData.hlsli"
#include "LightEvaluation.hlsli"
#include "LightGridCommon.hlsli"
#include "PhotoStyle.hlsli"
#include "VertexFactory.hlsli"

// 셰이더 스캐너는 매크로 정의 없이 이 파일을 컴파일하므로 기본 변형에는 Lambert를 쓴다.
// 명시적인 변형은 조명 모델 또는 뷰 모드 하나만 1로 설정한다.
#if !defined(LIGHTING_MODEL_GOURAUD) && !defined(LIGHTING_MODEL_LAMBERT) && !defined(LIGHTING_MODEL_PHONG) && !defined(LIGHTING_MODEL_UNLIT) && !defined(VIEW_MODE_WORLD_NORMAL)
    #define LIGHTING_MODEL_LAMBERT 1
#endif

#if (LIGHTING_MODEL_GOURAUD + LIGHTING_MODEL_LAMBERT + LIGHTING_MODEL_PHONG + LIGHTING_MODEL_UNLIT + VIEW_MODE_WORLD_NORMAL) != 1
    #error Exactly one lighting model or view mode must be enabled.
#endif

struct FAmbientLightInfo
{
    float4 ColorIntensity; // rgb: 선형 색상, a: 광도
};

cbuffer PerObject : register(b0)
{
    matrix World;
    matrix View;
    matrix Projection;
    matrix NormalMatrix; // World 행렬의 역행렬을 전치한 법선 변환 행렬
    float4 ShadowFlags; // w: editor visualization mesh, always unlit
    float4 OutlineParams; // x: 오브젝트 ID (0이면 외곽선 비활성), y: 화면 픽셀 단위 외곽선 두께
};

cbuffer Lighting : register(b1)
{
    FAmbientLightInfo Ambient;
    float4 CameraPosition;
    uint4 LightCounts; // x: 포인트 개수, y: 스포트 개수, z: 방향광 개수
    uint4 LightOffsets; // SceneLights에서 각 종류가 시작되는 위치, 순서는 위와 같음
    // 그림자는 광원마다 Light.ShadowMapChannel로 ScreenShadowMask(t13)에서 읽는다.
};

StructuredBuffer<FLightRenderParameters> SceneLights : register(t8);
StructuredBuffer<uint4> TileLightRanges : register(t9);
StructuredBuffer<uint> TilePointIndices : register(t10);
StructuredBuffer<uint> TileSpotIndices : register(t12);
// 그림자 광원마다 배정된 채널(R~A)에 Projection 결과가 들어 있다. 1 = 빛 받음.
Texture2D<float4> ScreenShadowMask : register(t13);

cbuffer MaterialParams : register(b2)
{
    float4 BaseColor;
    float4 Emissive;
    float4 SurfaceParams; // x: 노멀맵 Y 반전, y: Masked 알파 클립 임계값 (< 0이면 비활성), z: 컬러 텍스처 사용, w: 노멀맵 인코딩
    float4 UVTransform; // xy: 이동량, zw: 배율
    float4 SpecularColorShininess; // rgb: 정반사 색상, w: 광택 지수
    float4 FrozenLightDirEnabled; // xyz: 월드 공간 광원 전방 방향, w: 1 고정 광원, 2 섀도 맵 포함
    float4 FrozenLightColorIntensity; // xyz: 선형 RGB, w: 강도
    float4 FrozenAmbientColorIntensity; // xyz: 선형 RGB, w: 강도
    float4x4 FrozenPhotoWorldToShadowClip;
};

Texture2D ColorTexture : register(t0);
Texture2D NormalTexture : register(t1);
Texture2D<float> FrozenPhotoShadowMap : register(t2);

SamplerState ColorSampler : register(s0);

#if VF_LANDSCAPE
    #include "LandscapeSplat.hlsli"
#endif

struct VS_OUT
{
    float4 Position : SV_POSITION;
    float4 Color : COLOR;
    float2 UV : TEXCOORD0;
    float3 WorldNormal : TEXCOORD4;
    float4 WorldTangent : TEXCOORD5;
#if LIGHTING_MODEL_GOURAUD
    float3 VertexDiffuse : TEXCOORD1;
    float3 VertexSpecular : TEXCOORD2;
    float3 WorldPosition : TEXCOORD3;
#else
    float3 WorldPosition : TEXCOORD1;
    #if !VIEW_MODE_WORLD_NORMAL
        float ViewDepth : TEXCOORD2;
    #endif
#endif
    float BoneWeight : TEXCOORD6;
};

struct FUberOutput
{
    float4 LitColor : SV_Target0;
#if !VIEW_MODE_WORLD_NORMAL
    float2 OutlineMask : SV_Target1;
#endif
};

#if defined(MATERIAL_RENDER_STYLE_FILM_SLICE)
// 필름 슬라이스: 몸을 월드 높이 기준 가로 띠로 자르고, 띠 사이 틈을 버린다. 띠는 시간에 따라 위로 흐른다.
// 시간은 머티리얼 상수 Emissive.z(초)로 받는다.
static const float FilmBandHeight = 2.5f;   // 띠 + 틈 한 주기 (월드 단위)
static const float FilmGapRatio = 0.3f;     // 한 주기에서 잘려 나가는 비율
static const float FilmScrollSpeed = 3.0f;  // 띠가 올라가는 속도 (월드 단위/초)

float FilmHash(float N)
{
    return frac(sin(N * 91.345f) * 47453.5453f);
}

// 이 픽셀이 속한 띠 안에서의 위치(0~1, 틈이면 음수)를 돌려준다. 가끔 띠 하나가 거의 끊긴 것처럼 틈을 넓힌다
float FilmBandCoverage(float3 WorldPosition, float Time)
{
    const float Coord = (WorldPosition.z - Time * FilmScrollSpeed) / FilmBandHeight;
    const float Band = floor(Coord);
    const float Flicker = step(0.88f, FilmHash(Band * 17.0f + floor(Time * 8.0f)));
    const float Gap = lerp(FilmGapRatio, 0.75f, Flicker);
    return (frac(Coord) - Gap) / (1.0f - Gap);
}
#endif

#if defined(MATERIAL_RENDER_STYLE_PIXEL_ART)
// 뷰포트 높이에 맞춰 픽셀 아트 셀 크기를 계산한다.
float GetPixelArtCellSize()
{
    return GridViewHeight > 0 ? PhotoStylePixelCellSizeForHeight((float)GridViewHeight) : PhotoPixelCellSize;
}

// 원근 보간된 표면 속성을 사각 픽셀 중심에서 다시 계산한다.
float4 SamplePixelArtAttribute(float4 Value, float2 Offset, float InvW, float CellInvW)
{
    const float4 Weighted = Value * InvW;
    return (Weighted + ddx(Weighted) * Offset.x + ddy(Weighted) * Offset.y) / CellInvW;
}

// 색과 조명에 쓰는 표면 속성만 칸 중심에 맞추고 래스터 위치와 알파는 유지한다.
VS_OUT SnapPixelArtSurface(VS_OUT Input, float CellSize)
{
    const float2 CellCenter = (floor(Input.Position.xy / CellSize) + 0.5f) * CellSize;
    float2 Offset = CellCenter - Input.Position.xy;
    const float InvW = Input.Position.w;
    float CellInvW = InvW + ddx(InvW) * Offset.x + ddy(InvW) * Offset.y;
    // 칸 중심에서 원근 보간의 분모가 너무 작아지면 현재 픽셀의 속성을 사용한다.
    const bool bUseCellCenter = CellInvW > InvW * 0.5f;
    Offset = bUseCellCenter ? Offset : float2(0.0f, 0.0f);
    CellInvW = bUseCellCenter ? CellInvW : InvW;

    VS_OUT Result = Input;
    Result.UV = SamplePixelArtAttribute(float4(Input.UV, 0.0f, 0.0f), Offset, InvW, CellInvW).xy;
    Result.Color.rgb = SamplePixelArtAttribute(Input.Color, Offset, InvW, CellInvW).rgb;
#if !LIGHTING_MODEL_UNLIT
    Result.WorldNormal = SamplePixelArtAttribute(float4(Input.WorldNormal, 0.0f), Offset, InvW, CellInvW).xyz;
    Result.WorldTangent.xyz = SamplePixelArtAttribute(Input.WorldTangent, Offset, InvW, CellInvW).xyz;
#if LIGHTING_MODEL_GOURAUD
    Result.VertexDiffuse = SamplePixelArtAttribute(float4(Input.VertexDiffuse, 0.0f), Offset, InvW, CellInvW).xyz;
    Result.VertexSpecular = SamplePixelArtAttribute(float4(Input.VertexSpecular, 0.0f), Offset, InvW, CellInvW).xyz;
#else
    Result.WorldPosition = SamplePixelArtAttribute(float4(Input.WorldPosition, 0.0f), Offset, InvW, CellInvW).xyz;
#endif
#endif
    return Result;
}
#endif

// 광원의 그림자 (1 = 빛 받음). 채널이 없거나 이 물체의 bReceiveShadow가 꺼져 있으면 1.
// Gouraud는 채널을 받지 않으므로 정점 셰이더에서 불려도 마스크를 읽지 않는다.
float GetLightShadow(FLightRenderParameters Light, float3 PixelPosition)
{
    if (Light.ShadowMapChannel == INVALID_SHADOW_CHANNEL || ShadowFlags.x < 0.5f) return 1.0f;
    return ScreenShadowMask.Load(int3(int2(PixelPosition.xy), 0))[Light.ShadowMapChannel];
}


float3 DecodeMapNormal(float3 Sample, float Encoding)
{
    if (Encoding > 1.5f)
    {
        float2 XY = Encoding > 2.5f ? Sample.xy : Sample.xy * 2.0f - 1.0f;
        return float3(XY, sqrt(saturate(1.0f - dot(XY, XY))));
    }
    return Sample * 2.0f - 1.0f;
}

// 조명과 World Normal 보기가 같은 노멀맵 해석 및 TBN 변환을 사용한다.
float3 GetShadingNormal(VS_OUT Input, float2 OriginalUV)
{
#if defined(MATERIAL_RENDER_STYLE_PIXEL_ART)
    const float CellSize = GetPixelArtCellSize();
    const float2 UvDx = ddx(OriginalUV) * CellSize;
    const float2 UvDy = ddy(OriginalUV) * CellSize;
#endif
    float LengthSquared = dot(Input.WorldNormal, Input.WorldNormal);
    float3 N = LengthSquared > 1.0e-8f
        ? Input.WorldNormal * rsqrt(LengthSquared)
        : float3(0.0f, 0.0f, 1.0f);
    bool bHasMapNormal = SurfaceParams.w > 0.5f;
    float3 MapNormal = float3(0.0f, 0.0f, 1.0f);
    float4 Tangent = Input.WorldTangent;
#if VF_LANDSCAPE
    if (bLandscapeSplatEnabled)
    {
        bHasMapNormal = true;
        MapNormal = BlendLandscapeNormal(Input.UV, Input.WorldPosition);
    
        // 타일링 UV가 월드 XY이므로(U=+X, V=+Y) 탄젠트도 월드 축에서 구한다.
        const float Side = N.z < 0.0f ? -1.0f : 1.0f;
        Tangent = float4(Side * float3(N.z, 0.0f, -N.x), Side);
    }
    else
#endif
    if (bHasMapNormal)
    {
#if defined(MATERIAL_RENDER_STYLE_PIXEL_ART)
        MapNormal = DecodeMapNormal(NormalTexture.SampleGrad(ColorSampler, Input.UV, UvDx, UvDy).xyz, SurfaceParams.w);
#else
        MapNormal = DecodeMapNormal(NormalTexture.Sample(ColorSampler, Input.UV).xyz, SurfaceParams.w);
#endif
        if (SurfaceParams.x > 0.5f)
            MapNormal.y = -MapNormal.y;
    }
    
    if (bHasMapNormal)
    {
        float3 T = Tangent.xyz - N * dot(N, Tangent.xyz);
        float TangentLengthSquared = dot(T, T);
        if (TangentLengthSquared > 1.0e-8f)
        {
            T *= rsqrt(TangentLengthSquared);
            float3 B = cross(N, T) * Tangent.w;
            float3 MappedNormal = T * MapNormal.x + B * MapNormal.y + N * MapNormal.z;
            float MappedLengthSquared = dot(MappedNormal, MappedNormal);
            if (MappedLengthSquared > 1.0e-8f)
                N = MappedNormal * rsqrt(MappedLengthSquared);
        }
    }
    return N;
}

#if !VIEW_MODE_WORLD_NORMAL

#if defined(MATERIAL_RENDER_STYLE_PAINTERLY)
// 월드 좌표 기반 방향성 붓터치 노이즈(xy: 붓질 방향, z: 색면 농담)를 계산한다.
float3 PainterlyBrushField(float3 WorldPos)
{
    const float3 P = WorldPos * 0.032f;
    const float StrokeA = sin(P.x * 2.1f + cos(P.y * 1.7f + P.z * 1.3f));
    const float StrokeB = cos(P.y * 2.4f - sin(P.z * 1.9f + P.x * 1.5f));
    const float StrokeC = sin((P.x - P.y + P.z) * 2.8f + StrokeA * 1.4f);
    return float3(
        StrokeA * 0.65f + StrokeC * 0.35f,
        StrokeB * 0.65f - StrokeC * 0.35f,
        (StrokeA + StrokeB + StrokeC) * 0.3333f);
}

// 4사분면 Kuwahara 필터로 텍스처 잔무늬를 붓터치 색면 덩어리로 뭉개며 경계는 살린다.
float3 SamplePainterlyKuwahara(float2 UV, float2 BrushDir, float2 UvFootprint, float BaseMip)
{
    const float2 Dir = normalize(BrushDir + float2(0.01f, 0.01f));
    const float2 Perp = float2(-Dir.y, Dir.x);
    const float2 Radius = max(UvFootprint * 3.8f, float2(0.022f, 0.022f));
    const float2 StepU = Dir * Radius.x;
    const float2 StepV = Perp * Radius.y * 0.65f;
    const float SampleMip = max(2.4f, BaseMip + 1.4f);

    float3 BestMean = ColorTexture.SampleLevel(ColorSampler, UV, SampleMip).rgb;
    float BestVariance = 1.0e6f;

    [unroll]
    for (int Q = 0; Q < 4; ++Q)
    {
        const float Sx = (Q & 1) != 0 ? 1.0f : -1.0f;
        const float Sy = (Q & 2) != 0 ? 1.0f : -1.0f;
        float3 Sum = 0.0f;
        float3 SumSq = 0.0f;

        [unroll]
        for (int Iy = 0; Iy <= 1; ++Iy)
        {
            [unroll]
            for (int Ix = 0; Ix <= 1; ++Ix)
            {
                const float2 Offset = StepU * (Sx * (0.45f + Ix * 0.75f)) + StepV * (Sy * (0.45f + Iy * 0.75f));
                const float3 Sample = ColorTexture.SampleLevel(ColorSampler, UV + Offset, SampleMip).rgb;
                Sum += Sample;
                SumSq += Sample * Sample;
            }
        }

        const float3 Mean = Sum * 0.25f;
        const float3 Var3 = max(SumSq * 0.25f - Mean * Mean, 0.0f);
        const float Var = dot(Var3, float3(1.0f, 1.0f, 1.0f));
        if (Var < BestVariance)
        {
            BestVariance = Var;
            BestMean = Mean;
        }
    }
    return BestMean;
}
#endif

#if defined(MATERIAL_RENDER_STYLE_PAINTERLY) && !LIGHTING_MODEL_UNLIT
// 확산광을 밝고 화사한 인상파 구아슈의 3단계 색면 계조로 정리한다.
float3 ApplyPainterlyDiffuse(float3 Diffuse)
{
    const float Brightness = dot(Diffuse, PhotoStyleLumaWeights);
    const float MidBand = smoothstep(0.22f, 0.38f, Brightness);
    const float HighBand = smoothstep(0.58f, 0.76f, Brightness);
    const float BandedBrightness = lerp(0.40f, 0.70f, MidBand) + 0.30f * HighBand;
    return Diffuse * (BandedBrightness / max(Brightness, 1.0e-5f));
}
#endif

#if defined(MATERIAL_RENDER_STYLE_SKETCH)
// 월드 셀마다 영역 중심의 오프셋과 연필선 각도를 정할 값을 만든다.
float3 SketchCellRandom(float2 Cell)
{
    float3 Seed = frac(Cell.xyx * float3(0.1031f, 0.1030f, 0.0973f));
    Seed += dot(Seed, Seed.yxz + 33.33f);
    return frac((Seed.xxy + Seed.yzz) * Seed.zyx);
}

// 가장 가까운 중심을 찾아 불규칙한 영역마다 같은 연필선 각도를 사용한다.
float2 SketchHatchRegion(float2 Position, out float Angle)
{
    const float2 Cell = floor(Position);
    float NearestDistanceSquared = 4.0f;
    float2 NearestCenter = Cell + 0.5f;
    Angle = 0.0f;

    [unroll]
    for (int Y = -1; Y <= 1; ++Y)
    {
        [unroll]
        for (int X = -1; X <= 1; ++X)
        {
            const float2 Neighbor = Cell + float2(X, Y);
            const float3 Random = SketchCellRandom(Neighbor);
            const float2 Center = Neighbor + lerp(0.22f, 0.78f, Random.xy);
            const float2 Delta = Position - Center;
            const float DistanceSquared = dot(Delta, Delta);
            if (DistanceSquared < NearestDistanceSquared)
            {
                NearestDistanceSquared = DistanceSquared;
                NearestCenter = Center;
                Angle = Random.z * 3.14159265f;
            }
        }
    }
    return NearestCenter;
}

// 월드 표면 좌표에서 거리 비례 옥타브 스케일과 다방향 보로노이 연필 빗금을 계산한다.
float SketchWorldHatchBand(float2 SurfaceCoord, float RegionSize, float Spacing, float FaceSeed, bool bCross)
{
    float HatchAngle;
    const float2 SamplePos = SurfaceCoord / RegionSize + float2(FaceSeed, FaceSeed * 0.61f);
    const float2 RegionCenter = SketchHatchRegion(SamplePos, HatchAngle);
    const float2 LocalCoord = (SamplePos - RegionCenter) * RegionSize;
    const float Angle = bCross ? (HatchAngle + 1.12f) : HatchAngle;
    const float2 Axis = float2(cos(Angle), sin(Angle));
    const float Along = dot(LocalCoord, float2(-Axis.y, Axis.x));
    const float Wobble = sin(Along / max(Spacing * 1.8f, 1.0e-3f) + FaceSeed) * 0.08f;
    const float Phase = dot(LocalCoord, Axis) / Spacing + Wobble;
    const float Dist = abs(frac(Phase) - 0.5f);
    const float Width = bCross ? 0.145f : 0.165f;
    const float AA = clamp(fwidth(Phase) * 0.85f, 0.03f, 0.25f);
    return 1.0f - smoothstep(Width - AA, Width + AA, Dist);
}

// 물체 표면에 고정된 Triplanar 월드 빗금을 계산해 시점·거리에 따라 빗금이 바뀌지 않게 한다.
void SketchSurfaceHatch(float3 WorldPos, float3 WorldNormal, out float OutHatch, out float OutCrossHatch)
{
    const float3 N = normalize(WorldNormal + float3(0.0f, 0.0f, 1.0e-5f));
    const float3 AbsN = abs(N);
    float2 SurfaceCoord;
    float FaceSeed;
    if (AbsN.z >= AbsN.x && AbsN.z >= AbsN.y)
    {
        SurfaceCoord = WorldPos.xy;
        FaceSeed = N.z >= 0.0f ? 1.7f : 3.3f;
    }
    else if (AbsN.x >= AbsN.y)
    {
        SurfaceCoord = WorldPos.yz;
        FaceSeed = N.x >= 0.0f ? 5.9f : 8.1f;
    }
    else
    {
        SurfaceCoord = WorldPos.xz;
        FaceSeed = N.y >= 0.0f ? 11.3f : 14.7f;
    }

    OutHatch = SketchWorldHatchBand(SurfaceCoord, 110.0f, 8.0f, FaceSeed, false);
    OutCrossHatch = SketchWorldHatchBand(SurfaceCoord, 110.0f, 5.5f, FaceSeed + 4.1f, true);
}

// 시선에 비스듬한 표면과 법선 변화가 큰 부분을 연필 윤곽으로 강조한다.
float SketchContour(VS_OUT Input, float3 ShadingNormal)
{
    // 원근에서는 픽셀에서 카메라로 향하고, 직교에서는 뷰 행렬의 전방 축을 뒤집는다.
    const float3 ToEye = Projection[0][3] != 0.0f
        ? normalize(CameraPosition.xyz - Input.WorldPosition)
        : -float3(View[0][0], View[1][0], View[2][0]);
    const float Facing = abs(dot(Input.WorldNormal, ToEye)) / max(length(Input.WorldNormal), 1.0e-4f);
    const float Silhouette = 1.0f - smoothstep(0.08f, 0.24f, Facing);
    const float NormalChange = max(length(ddx(ShadingNormal)), length(ddy(ShadingNormal)));
    const float Crease = smoothstep(0.12f, 0.32f, NormalChange);
    return max(Silhouette, Crease * 0.8f);
}
#endif

// 기본값은 머티리얼 값이고, 지형 Splat은 PS에서 덮어쓴다.
static float4 SurfaceSpecular = SpecularColorShininess;

float3 CalculateAmbientLight(FAmbientLightInfo Info)
{
    return Info.ColorIntensity.rgb * max(Info.ColorIntensity.a, 0.0f);
}

void AddLight(inout FLightResult Result, float3 N, float3 V, float3 L,
    float3 Radiance, bool bIncludeSpecular)
{
    AccumulateLight(Result, N, V, L, Radiance, SurfaceSpecular.rgb,
        SurfaceSpecular.w, bIncludeSpecular);
}

void CalculateDirectionalLight(inout FLightResult Result, FLightRenderParameters Info, float3 N, float3 V, bool bIncludeSpecular)
{
    if (Info.Intensity <= 0.0f)
    {
        return;
    }
    
    float3 L = normalize(-Info.Direction);
    float3 Radiance = Info.Color * Info.Intensity;
    
    AddLight(Result, N, V, L, Radiance, bIncludeSpecular);
}

void CalculatePointLight(inout FLightResult Result, FLightRenderParameters Info,
    float3 P, float3 N, float3 V, bool bIncludeSpecular)
{
    float3 ToLight = Info.Position - P;
    float DistanceSquared = dot(ToLight, ToLight);
    float RadiusSquared = Info.Radius * Info.Radius;
    if (RadiusSquared <= 0.0f || DistanceSquared >= RadiusSquared || DistanceSquared < 1.0e-8f)
        return;
    float Distance = sqrt(max(DistanceSquared, 1.0e-6f));
    // Point Light의 RadiusFallOff를 반경 감쇠 지수로 사용한다.
    float Fade = pow(saturate(1.0f - Distance / Info.Radius), max(Info.FalloffExponent, 0.0f));
    if (Fade <= 0.0f) return;
    float3 L = ToLight / Distance;
    float3 Radiance = Info.Color * max(Info.Intensity, 0.0f) * Fade;
    AddLight(Result, N, V, L, Radiance, bIncludeSpecular);
}

void CalculateSpotLight(inout FLightResult Result, FLightRenderParameters Info, float3 P, float3 N, float3 V, bool bIncludeSpecular)
{
    float3 ToLight = Info.Position - P;
    float DistanceSquared = dot(ToLight, ToLight);
    float RadiusFade = CalculateDistanceAttenuation(DistanceSquared, Info.Radius * Info.Radius);
    if (RadiusFade <= 0.0f) return;
    float3 L = ToLight / sqrt(max(DistanceSquared, 1.0e-6f));
	float ConeCos = dot(-L, normalize(Info.Direction));
	float ConeFade = CalculateConeAttenuation(ConeCos, Info.InnerConeCos, Info.OuterConeCos);
	ConeFade = pow(ConeFade, max(Info.FalloffExponent, 0.0001f));

	float3 Radiance = Info.Color * max(Info.Intensity, 0.0f) * ConeFade * RadiusFade;

    AddLight(Result, N, V, L, Radiance, bIncludeSpecular);
}

FLightResult CalculateBaseLighting(float3 PixelPosition, float3 P, float ViewDepth, float3 N, float3 V, bool bIncludeSpecular)
{
    FLightResult Result;
    Result.Diffuse = CalculateAmbientLight(Ambient);
    Result.Specular = 0.0f;

    [loop]
    for (uint DirectionalIndex = 0; DirectionalIndex < LightCounts.z; ++DirectionalIndex)
    {
        FLightRenderParameters Light = SceneLights[LightOffsets.z + DirectionalIndex];
        
        float Shadow = GetLightShadow(Light, PixelPosition);
            
        FLightResult DirectionalResult = (FLightResult) 0;
        CalculateDirectionalLight(DirectionalResult, Light, N, V, bIncludeSpecular);
        DirectionalResult.Diffuse *= Shadow;
        DirectionalResult.Specular *= Shadow;
         
        Result.Diffuse += DirectionalResult.Diffuse;
        Result.Specular += DirectionalResult.Specular;
    }
    
    return Result;
}

void AddAllLocalLights(inout FLightResult Result, float3 PixelPosition, float3 P, float3 N,
    float3 V, bool bIncludeSpecular)
{
    [loop]
    for (uint PointIndex = 0; PointIndex < LightCounts.x; ++PointIndex)
    {
        FLightRenderParameters Light = SceneLights[LightOffsets.x + PointIndex];

        float Shadow = GetLightShadow(Light, PixelPosition);

        FLightResult PointResult = (FLightResult) 0;
        CalculatePointLight(PointResult, SceneLights[LightOffsets.x + PointIndex], P, N, V, bIncludeSpecular);
         
        Result.Diffuse += PointResult.Diffuse * Shadow;
        Result.Specular += PointResult.Specular * Shadow;
    }
    [loop]
    for (uint SpotIndex = 0; SpotIndex < LightCounts.y; ++SpotIndex)
    {
        FLightRenderParameters Light = SceneLights[LightOffsets.y + SpotIndex];
        
        float Shadow = GetLightShadow(Light, PixelPosition);
            
        FLightResult SpotResult = (FLightResult) 0;
        CalculateSpotLight(SpotResult, Light, P, N, V, bIncludeSpecular);

        Result.Diffuse += SpotResult.Diffuse * Shadow;
        Result.Specular += SpotResult.Specular * Shadow;
    }
}

// 광원 공간에서 네 번 깊이를 비교하고 보간해 촬영 시점의 그림자 경계를 샘플링한다.
float SampleFrozenPhotoShadow(float3 WorldPosition)
{
    if (FrozenLightDirEnabled.w < 1.5f || ShadowFlags.x < 0.5f)
        return 1.0f;

    float3 Clip = mul(float4(WorldPosition, 1.0f), FrozenPhotoWorldToShadowClip).xyz;
    float2 UV = Clip.xy * float2(0.5f, -0.5f) + 0.5f;
    if (any(UV < 0.0f) || any(UV > 1.0f) || Clip.z < 0.0f || Clip.z > 1.0f)
        return 1.0f;

    uint Width, Height;
    FrozenPhotoShadowMap.GetDimensions(Width, Height);
    int2 Limit = int2(Width, Height) - 1;
    float2 Texel = UV * float2(Width, Height) - 0.5f;
    int2 Base = int2(floor(Texel));
    float2 Weight = frac(Texel);
    float Depth = Clip.z - 1.0f / 65535.0f;
    float A = Depth <= FrozenPhotoShadowMap.Load(int3(clamp(Base, 0, Limit), 0)) ? 1.0f : 0.0f;
    float B = Depth <= FrozenPhotoShadowMap.Load(int3(clamp(Base + int2(1, 0), 0, Limit), 0)) ? 1.0f : 0.0f;
    float C = Depth <= FrozenPhotoShadowMap.Load(int3(clamp(Base + int2(0, 1), 0, Limit), 0)) ? 1.0f : 0.0f;
    float D = Depth <= FrozenPhotoShadowMap.Load(int3(clamp(Base + int2(1, 1), 0, Limit), 0)) ? 1.0f : 0.0f;
    return lerp(lerp(A, B, Weight.x), lerp(C, D, Weight.x), Weight.y);
}

// 사진 배치 조각의 로컬 고정 광원 (Directional + Ambient).
FLightResult CalculateFrozenPhotoLighting(float3 P, float3 Normal, bool bIncludeSpecular, float Shadow)
{
    FLightResult Result;
    Result.Diffuse = FrozenAmbientColorIntensity.rgb * max(FrozenAmbientColorIntensity.a, 0.0f);
    Result.Specular = 0.0f;
    if (FrozenLightColorIntensity.a > 0.0f)
    {
        float3 N = normalize(Normal);
        float3 ToCamera = CameraPosition.xyz - P;
        float3 V = ToCamera * rsqrt(max(dot(ToCamera, ToCamera), 1.0e-8f));
        float3 L = normalize(-FrozenLightDirEnabled.xyz);
        float3 Radiance = FrozenLightColorIntensity.rgb * (FrozenLightColorIntensity.a * Shadow);
        AddLight(Result, N, V, L, Radiance, bIncludeSpecular);
    }
    return Result;
}

FLightResult CalculateLighting(float3 PixelPosition, float3 P, float ViewDepth, float3 Normal, bool bIncludeSpecular)
{
    float3 N = normalize(Normal);
    float3 ToCamera = CameraPosition.xyz - P;
    float3 V = ToCamera * rsqrt(max(dot(ToCamera, ToCamera), 1.0e-8f));
    FLightResult Result = CalculateBaseLighting(PixelPosition, P, ViewDepth, N, V, bIncludeSpecular);
    AddAllLocalLights(Result, PixelPosition, P, N, V, bIncludeSpecular);
    return Result;
}

// 타일 목록의 인덱스는 kim의 공유 SceneLights 안에서 종류별 시작 위치에 더한다.
FLightResult CalculateTiledLighting(float3 PixelPosition, float3 P, float ViewDepth, float3 Normal, bool bIncludeSpecular)
{
    float3 N = normalize(Normal);
    float3 ToCamera = CameraPosition.xyz - P;
    float3 V = ToCamera * rsqrt(max(dot(ToCamera, ToCamera), 1.0e-8f));
    FLightResult Result = CalculateBaseLighting(PixelPosition, P, ViewDepth, N, V, bIncludeSpecular);

    if (GridMode == LIGHT_GRID_MODE_OFF)
    {
        // Off는 업로드된 전체 로컬 광원을 평가한다.
        AddAllLocalLights(Result, PixelPosition, P, N, V, bIncludeSpecular);
    }
    else
    {
        // SV_POSITION.xy는 픽셀 위치, z는 현재 표면의 DeviceZ다.
        uint CellIndex = GetLightGridCellIndex(uint2(PixelPosition.xy), PixelPosition.z);
        uint4 Range = TileLightRanges[CellIndex];
        bool UsePointList = Range.x != 0xffffffffu;
        bool UseSpotList = Range.z != 0xffffffffu;
        uint PointCount = UsePointList ? Range.y : LightCounts.x;
        uint SpotCount = UseSpotList ? Range.w : LightCounts.y;

        // 예약 실패한 종류만 전체 배열을 평가하는 기존 fallback을 유지한다.
        [loop]
        for (uint PointListIndex = 0; PointListIndex < PointCount; ++PointListIndex)
        {
            uint LightIndex = UsePointList ? TilePointIndices[Range.x + PointListIndex] : PointListIndex;
            
            FLightRenderParameters Light = SceneLights[LightOffsets.x + LightIndex];

            float Shadow = GetLightShadow(Light, PixelPosition);
            
            FLightResult PointResult = (FLightResult) 0;
            CalculatePointLight(PointResult, Light, P, N, V, bIncludeSpecular);
         
            Result.Diffuse += PointResult.Diffuse * Shadow;
            Result.Specular += PointResult.Specular * Shadow;
        }

        [loop]
        for (uint SpotListIndex = 0; SpotListIndex < SpotCount; ++SpotListIndex)
        {
            uint LightIndex = UseSpotList ? TileSpotIndices[Range.z + SpotListIndex] : SpotListIndex;
            
            FLightRenderParameters Light = SceneLights[LightOffsets.y + LightIndex];
            
            float Shadow = GetLightShadow(Light, PixelPosition);
            
            FLightResult SpotResult = (FLightResult) 0;
            CalculateSpotLight(SpotResult, Light, P, N, V, bIncludeSpecular);
            
            Result.Diffuse += SpotResult.Diffuse * Shadow;
            Result.Specular += SpotResult.Specular * Shadow;
        }
    }
    return Result;
}

#endif


// Week11 Unreal 스타일 본 가중치 히트맵 그라디언트 (0: 마젠타 -> 파랑 -> 하늘 -> 초록 -> 노랑 -> 빨강)
float3 CalculateBoneWeightHeatmap(float Weight)
{
    const float t = saturate(Weight);
    const float3 MagentaColor = float3(160.0f / 255.0f, 32.0f / 255.0f, 240.0f / 255.0f);
    const float3 BlueColor    = float3(0.0f, 0.05f, 0.95f);
    const float3 CyanColor    = float3(0.0f, 0.95f, 0.95f);
    const float3 GreenColor   = float3(0.1f, 0.95f, 0.1f);
    const float3 YellowColor  = float3(1.0f, 0.90f, 0.0f);
    const float3 RedColor     = float3(1.0f, 0.05f, 0.05f);

    if (t < 0.08f)
    {
        float u = t / 0.08f;
        u = u * u * (3.0f - 2.0f * u);
        return lerp(MagentaColor, BlueColor, u);
    }
    else if (t < 0.22f)
    {
        return lerp(BlueColor, CyanColor, (t - 0.08f) / (0.22f - 0.08f));
    }
    else if (t < 0.40f)
    {
        return lerp(CyanColor, GreenColor, (t - 0.22f) / (0.40f - 0.22f));
    }
    else if (t < 0.55f)
    {
        return lerp(GreenColor, YellowColor, (t - 0.40f) / (0.55f - 0.40f));
    }
    else if (t < 0.72f)
    {
        return lerp(YellowColor, RedColor, (t - 0.55f) / (0.72f - 0.55f));
    }
    return RedColor;
}

VS_OUT Uber_VS(FVertexFactoryInput Input)
{
    VS_OUT Output;
    const FVFIntermediates VF = VF_GetIntermediates(Input, World, NormalMatrix);
    float4 WorldPosition = float4(VF.WorldPosition, 1.0f);
    float4 ViewPosition = mul(WorldPosition, View);
    Output.Position = mul(ViewPosition, Projection);
    Output.Color = VF.Color;
    Output.BoneWeight = 0.0f;
    if (ShadowFlags.y > 0.5f)
    {
#if VF_GPU_SKIN
        const uint Bone = (uint)(ShadowFlags.y - 0.5f);   // 본 번호 + 1로 실은 값을 되돌린다
        Output.BoneWeight = GpuSkinWeightForBone(Input.BlendIndices, Input.BlendWeights, Bone);
#else
        Output.BoneWeight = VF.Color.r;
#endif
    }

#if VF_LANDSCAPE
    Output.UV = VF.UV; // 지형 전체 0~1 Splat UV
#else
    Output.UV = VF.UV * UVTransform.zw + UVTransform.xy;
#endif

    float3 N = VF.WorldNormal;
    Output.WorldNormal = N;
    Output.WorldTangent = VF.WorldTangent;
#if LIGHTING_MODEL_GOURAUD
    Output.VertexDiffuse = 1.0f;
    Output.VertexSpecular = 0.0f;
    if (ShadowFlags.w < 0.5f)
    {
#if VF_LANDSCAPE
        if (bLandscapeSplatEnabled)
            SurfaceSpecular.rgb = 1.0f;
#endif
        FLightResult Lit;
        if (FrozenLightDirEnabled.w > 0.5f)
            Lit = CalculateFrozenPhotoLighting(WorldPosition.xyz, N, true, 1.0f);
        else
            Lit = CalculateLighting(float3(0.0f, 0.0f, 0.0f), WorldPosition.xyz, ViewPosition.x, N, true);
        Output.VertexDiffuse = Lit.Diffuse;
        Output.VertexSpecular = Lit.Specular;
    }
    Output.WorldPosition = WorldPosition.xyz;
#else
    Output.WorldPosition = WorldPosition.xyz;
    #if !VIEW_MODE_WORLD_NORMAL
        Output.ViewDepth = ViewPosition.x;
    #endif
#endif
    return Output;
}

FUberOutput Uber_PS(VS_OUT Input, bool bIsFrontFace : SV_IsFrontFace)
{
    FUberOutput Output;
    const float2 OriginalUV = Input.UV;
#if defined(MATERIAL_RENDER_STYLE_PIXEL_ART)
    const float PixelCellSize = GetPixelArtCellSize();
    const float2 UvDx = ddx(OriginalUV) * PixelCellSize;
    const float2 UvDy = ddy(OriginalUV) * PixelCellSize;
    Input = SnapPixelArtSurface(Input, PixelCellSize);
#endif
    float3 ShadingNormal = GetShadingNormal(Input, OriginalUV);
#if defined(MATERIAL_RENDER_STYLE_PAINTERLY) && !VIEW_MODE_WORLD_NORMAL
    const float3 PainterlyBrush = PainterlyBrushField(Input.WorldPosition);
    ShadingNormal = normalize(ShadingNormal + PainterlyBrush * 0.20f);
#endif
#if defined(MATERIAL_RENDER_STYLE_SKETCH) && !VIEW_MODE_WORLD_NORMAL
    float Hatch = 0.0f;
    float CrossHatch = 0.0f;
    SketchSurfaceHatch(Input.WorldPosition, Input.WorldNormal, Hatch, CrossHatch);
    const float Contour = SketchContour(Input, ShadingNormal);
#endif
    // 양면 머티리얼의 뒷면은 법선을 뒤집어 앞면처럼 조명한다
    if (!bIsFrontFace)
    {
        ShadingNormal = -ShadingNormal;
    }
#if defined(MATERIAL_RENDER_STYLE_FILM_SLICE)
    // 띠 사이 틈은 버린다. 깊이 프리패스도 이 셰이더로 그리므로 틈으로 뒤 배경이 보인다
    const float FilmCoverage = FilmBandCoverage(Input.WorldPosition, Emissive.z);
    clip(FilmCoverage);
#endif
    // Masked: 알파가 임계값보다 작은 픽셀은 버린다 (깊이 프리패스도 이 셰이더로 그린다)
    if (SurfaceParams.y >= 0.0f)
    {
        float MaskAlpha = BaseColor.a;
        if (SurfaceParams.z > 0.5f)
        {
            MaskAlpha *= ColorTexture.Sample(ColorSampler, OriginalUV).a;
        }
        else
        {
            MaskAlpha *= Input.Color.a;
        }
        clip(MaskAlpha - SurfaceParams.y);
    }
    // 물감 번짐 복원 (Emissive.w < -0.5: PaintReveal = clamp(-Emissive.w - 1.0, 0..1))
    float PaintEdgeFactor = 0.0f;
    if (Emissive.w < -0.5f)
    {
        float Reveal = saturate(-Emissive.w - 1.0f);
        float3 P = Input.WorldPosition * 0.024f;
        float N1 = sin(P.x * 1.7f + cos(P.y * 2.1f + P.z * 1.3f)) * 0.5f + 0.5f;
        float N2 = sin(P.y * 3.9f - cos(P.z * 3.3f + P.x * 2.7f)) * 0.5f + 0.5f;
        float N3 = sin((P.x + P.y - P.z) * 6.5f + cos((P.x - P.z) * 5.2f)) * 0.5f + 0.5f;
        float PaintMask = N1 * 0.55f + N2 * 0.30f + N3 * 0.15f;
        float Threshold = lerp(-0.08f, 1.08f, Reveal);
        float Dist = Threshold - PaintMask;
        clip(Dist);
        PaintEdgeFactor = 1.0f - smoothstep(0.0f, 0.12f, Dist);
    }
#if VIEW_MODE_WORLD_NORMAL
    Output.LitColor = float4(ShadingNormal * 0.5f + 0.5f, 1.0f);
#else
    Output.OutlineMask = OutlineParams.xy;
    if (ShadowFlags.y > 0.5f)
    {
        const float3 HeatColor = CalculateBoneWeightHeatmap(Input.BoneWeight);
        if (ShadowFlags.z > 0.5f)
        {
            const float3 WireColor = (ShadowFlags.z > 1.5f)
                ? float3(1.0f, 1.0f, 1.0f)
                : saturate(HeatColor * 1.35f + float3(0.08f, 0.08f, 0.08f));
            Output.LitColor = float4(WireColor, 1.0f);
            return Output;
        }

        const float3 HeatmapL = normalize(CameraPosition.xyz - Input.WorldPosition);
        const float HalfLambert = dot(ShadingNormal, HeatmapL) * 0.5f + 0.5f;
        const float LightingFactor = HalfLambert * 0.7f + 0.3f;
        Output.LitColor = float4(HeatColor * LightingFactor, 1.0f);
        return Output;
    }
    float4 SurfaceColor;
#if VF_LANDSCAPE
    if (bLandscapeSplatEnabled)
    {
        SurfaceColor = float4(BlendLandscapeDiffuse(Input.UV, Input.WorldPosition), 1.0f);
        SurfaceSpecular = BlendLandscapeSpecular(Input.UV);
    }
    else
#endif
    if (SurfaceParams.z > 0.5f)
    {
        float4 TextureColor = ColorTexture.Sample(ColorSampler, OriginalUV);
#if defined(MATERIAL_RENDER_STYLE_PAINTERLY)
        // Kuwahara 붓터치 필터와 UV 왜곡으로 텍스처 잔무늬까지 유화 색면으로 뭉갠다.
        const float2 PainterlyUV = Input.UV + PainterlyBrush.xy * 0.024f;
        const float BaseMip = ColorTexture.CalculateLevelOfDetail(ColorSampler, OriginalUV);
        TextureColor.rgb = SamplePainterlyKuwahara(PainterlyUV, PainterlyBrush.xy, fwidth(OriginalUV), BaseMip);
#elif defined(MATERIAL_RENDER_STYLE_PIXEL_ART)
        // 칸으로 이동하기 전의 UV 기울기로 색 텍스처 밉을 고른다.
        TextureColor.rgb = ColorTexture.SampleGrad(ColorSampler, Input.UV, UvDx, UvDy).rgb;
#endif
        SurfaceColor = float4(pow(max(TextureColor.rgb, 0.0f), 2.2f), TextureColor.a);
#if VF_MESH_PARTICLE
        // 텍스처가 있으면 정점 색을 쓰지 않으므로 파티클 색(Color/ColorOverLife 모듈)을 여기서 곱한다
        SurfaceColor *= Input.Color;
#endif
    }
    else
    {
        SurfaceColor = Input.Color;
    }
    float3 Albedo = SurfaceColor.rgb * BaseColor.rgb;
#if defined(MATERIAL_RENDER_STYLE_PAINTERLY)
    Albedo *= (1.0f + PainterlyBrush.z * 0.10f);
#endif
    if (PaintEdgeFactor > 0.001f)
    {
        // 물감이 번져 들어오는 경계선: 채도 높은 진한 물감 엣지
        float3 PaintEdgeColor = float3(0.24f, 0.16f, 0.62f);
        Albedo = lerp(Albedo, PaintEdgeColor, PaintEdgeFactor * 0.85f);
    }
    float3 Diffuse = 1.0f;
    float3 Specular = 0.0f;

    // 에디터 표시용 메시도 같은 배치에 섞일 수 있으므로 오브젝트별로 조명을 건너뛴다.
    if (ShadowFlags.w < 0.5f)
    {
#if LIGHTING_MODEL_GOURAUD
    Diffuse = Input.VertexDiffuse;
    Specular = Input.VertexSpecular;
    if (FrozenLightDirEnabled.w > 1.5f)
    {
        float Shadow = SampleFrozenPhotoShadow(Input.WorldPosition);
        float3 Ambient = FrozenAmbientColorIntensity.rgb * max(FrozenAmbientColorIntensity.a, 0.0f);
        Diffuse = lerp(Ambient, Diffuse, Shadow);
        Specular *= Shadow;
    }
#if VF_LANDSCAPE
    if (bLandscapeSplatEnabled)
        Specular *= SurfaceSpecular.rgb;
#endif
#elif LIGHTING_MODEL_LAMBERT
    // 픽셀 위치와 깊이를 함께 전달한다.
    if (FrozenLightDirEnabled.w > 0.5f)
        Diffuse = CalculateFrozenPhotoLighting(Input.WorldPosition, ShadingNormal, false,
                                              SampleFrozenPhotoShadow(Input.WorldPosition)).Diffuse;
    else
        Diffuse = CalculateTiledLighting(Input.Position.xyz, Input.WorldPosition, Input.ViewDepth, ShadingNormal, false).Diffuse;
#elif LIGHTING_MODEL_PHONG
    // 같은 목록 선택 경로에서 기존 Blinn-Phong 조명을 계산한다.
    FLightResult Lit;
    if (FrozenLightDirEnabled.w > 0.5f)
        Lit = CalculateFrozenPhotoLighting(Input.WorldPosition, ShadingNormal, true,
                                          SampleFrozenPhotoShadow(Input.WorldPosition));
    else
        Lit = CalculateTiledLighting(Input.Position.xyz, Input.WorldPosition, Input.ViewDepth, ShadingNormal, true);
    Diffuse = Lit.Diffuse;
    Specular = Lit.Specular;
#elif LIGHTING_MODEL_UNLIT
    // 조명·그림자를 계산하지 않고 표면 색을 그대로 낸다.
    // Emissive.w > 0.5이면 이미 ACES 톤맵된 텍스처이므로 역톤맵으로 원래 색감을 복원한다.
    if (Emissive.w > 0.5f)
    {
        const float A = 2.51f, B = 0.03f, C = 2.43f, D = 0.59f, E = 0.14f;
        float3 Y = clamp(Albedo, 0.0f, 0.999f);
        float3 TermA = A - C * Y;
        float3 TermB = B - D * Y;
        float3 Disc = max(TermB * TermB + 4.0f * TermA * E * Y, 0.0f);
        Albedo = max((-TermB + sqrt(Disc)) / (2.0f * TermA), 0.0f);
    }
    Diffuse = 1.0f;
#endif
#if defined(MATERIAL_RENDER_STYLE_PAINTERLY) && !LIGHTING_MODEL_UNLIT
    Diffuse = ApplyPainterlyDiffuse(Diffuse);
    Specular *= 0.05f;
#endif
    }

#if defined(MATERIAL_RENDER_STYLE_FILM_SLICE)
    // Emissive.z는 시간이므로 더하지 않는다. 색은 원래 머티리얼 그대로 두고 잘린 모양만 낸다
    float3 LitColor = Albedo * Diffuse + Specular;
#else
    float3 LitColor = Albedo * Diffuse + Specular + Emissive.rgb;
#endif
#if defined(MATERIAL_RENDER_STYLE_GRAYSCALE)
    LitColor = PhotoStyleApplyGrayscale(LitColor, Input.Position.xy, true);
#elif defined(MATERIAL_RENDER_STYLE_PAINTERLY)
    const float PaintBrightness = dot(Diffuse, PhotoStyleLumaWeights);
    LitColor = PhotoStyleApplyPainterlyTone(LitColor, PaintBrightness, Input.Position.xy * 0.85f, true);
#elif defined(MATERIAL_RENDER_STYLE_SKETCH)
    // 조명과 알베도 명암을 함께 반영해 종이·빗금·교차빗금·진한 흑연 단계를 표현한다.
    const float DiffuseLuma = saturate(dot(Diffuse, PhotoStyleLumaWeights));
    const float AlbedoLuma = saturate(pow(max(dot(Albedo, PhotoStyleLumaWeights), 0.0f), 1.0f / 2.2f));
    const float Brightness = saturate(DiffuseLuma * lerp(0.55f, 1.08f, AlbedoLuma));
    const float Strokes = Hatch * 0.88f * (1.0f - smoothstep(0.64f, 0.76f, Brightness));
    const float CrossStrokes = CrossHatch * 0.86f * (1.0f - smoothstep(0.34f, 0.46f, Brightness));
    const float DeepShadow = 0.52f * (1.0f - smoothstep(0.10f, 0.22f, Brightness));
    const float HatchCoverage = 1.0f - (1.0f - Strokes) * (1.0f - CrossStrokes) * (1.0f - DeepShadow);
    const float Graphite = max(Contour, HatchCoverage);
    LitColor = lerp(PhotoStyleSketchPaperColor(Input.Position.xy), PhotoSketchGraphite, Graphite);
#elif defined(MATERIAL_RENDER_STYLE_PIXEL_ART)
    const int2 PixelCell = int2(floor(Input.Position.xy / PixelCellSize));
    LitColor = PhotoStyleApplyPixelArt(LitColor, PixelCell, true);
#endif
    Output.LitColor = float4(LitColor, SurfaceColor.a * BaseColor.a);
#endif
    return Output;
}

// 현재 리소스 매니저는 .hlsl 파일을 스캔할 때 mainVS/mainPS 진입점을 찾는다.
VS_OUT mainVS(FVertexFactoryInput Input) { return Uber_VS(Input); }
FUberOutput mainPS(VS_OUT Input, bool bIsFrontFace : SV_IsFrontFace) { return Uber_PS(Input, bIsFrontFace); }
