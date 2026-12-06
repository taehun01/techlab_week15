#include "PhotoStyle.hlsli"

Texture2D<float4> SceneColor : register(t0);

cbuffer PhotoFilterConstants : register(b0)
{
    float4 Frame;
    uint Style;
    uint3 Padding;
};

// 정점 버퍼 없이 화면 전체를 덮는 삼각형을 만든다.
float4 mainVS(uint VertexID : SV_VertexID) : SV_POSITION
{
    float2 UV = float2((VertexID << 1) & 2, VertexID & 2);
    return float4(UV * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
}

// 이웃 픽셀을 읽을 때 뷰파인더 바깥의 색이 섞이지 않도록 한다.
float3 ReadFilmColor(int2 Pixel, int2 Origin, int2 Limit)
{
    return SceneColor.Load(int3(clamp(Pixel, Origin, Limit), 0)).rgb;
}

// 뷰파인더, 썸네일, 배경판에 사용할 필름 스타일을 같은 화면 좌표계에서 계산한다.
float4 mainPS(float4 Position : SV_POSITION) : SV_TARGET
{
    int2 Pixel = int2(Position.xy);
    int2 Origin = int2(Frame.xy);
    int2 Limit = Origin + int2(Frame.zw) - 1;
    float4 Color = SceneColor.Load(int3(Pixel, 0));
    if (any(Pixel < Origin) || any(Pixel > Limit) || Style == 0)
        return Color;

    float Luma = dot(Color.rgb, PhotoStyleLumaWeights);
    if (Style == 1)
        return float4(PhotoStyleApplyGrayscale(Color.rgb, Position.xy, false), Color.a);

    float2 FilmPixel = (Position.xy - Frame.xy) * (768.0f / max(Frame.w, 1.0f));
    if (Style == 4)
    {
        float CellSize = PhotoStylePixelCellSizeForHeight(Frame.w);
        float2 LocalPos = Position.xy - Frame.xy;
        int2 CellIdx = int2(floor(LocalPos / CellSize));
        float2 CellCenter = (float2(CellIdx) + 0.5f) * CellSize;
        float3 Sample = ReadFilmColor(Origin + int2(CellCenter), Origin, Limit);
        return float4(PhotoStyleApplyPixelArt(Sample, CellIdx, false), Color.a);
    }

    int Step = max(1, int(round(Frame.w / 384.0f)));
    float3 Left = ReadFilmColor(Pixel - int2(Step, 0), Origin, Limit);
    float3 Right = ReadFilmColor(Pixel + int2(Step, 0), Origin, Limit);
    float3 Top = ReadFilmColor(Pixel - int2(0, Step), Origin, Limit);
    float3 Bottom = ReadFilmColor(Pixel + int2(0, Step), Origin, Limit);
    float Edge = dot(abs(Right - Left) + abs(Bottom - Top), PhotoStyleLumaWeights);

    if (Style == 2)
    {
        int KStep = max(2, int(round(Frame.w / 180.0f)));
        float3 BestMean = Color.rgb;
        float BestVar = 1.0e6f;
        [unroll]
        for (int Q = 0; Q < 4; ++Q)
        {
            int Sx = (Q & 1) != 0 ? 1 : -1;
            int Sy = (Q & 2) != 0 ? 1 : -1;
            float3 Sum = 0.0f;
            float3 SumSq = 0.0f;
            [unroll]
            for (int Iy = 0; Iy <= 1; ++Iy)
            {
                [unroll]
                for (int Ix = 0; Ix <= 1; ++Ix)
                {
                    int2 SamplePos = Pixel + int2(Sx * (Ix + 1) * KStep, Sy * (Iy + 1) * KStep);
                    float3 S = ReadFilmColor(SamplePos, Origin, Limit);
                    Sum += S;
                    SumSq += S * S;
                }
            }
            float3 Mean = Sum * 0.25f;
            float3 Var3 = max(SumSq * 0.25f - Mean * Mean, 0.0f);
            float Var = dot(Var3, float3(1.0f, 1.0f, 1.0f));
            if (Var < BestVar)
            {
                BestVar = Var;
                BestMean = Mean;
            }
        }
        float WashLuma = dot(BestMean, PhotoStyleLumaWeights);
        float3 Wash = PhotoStyleApplyPainterlyTone(BestMean, WashLuma, FilmPixel * 0.85f, false);
        return float4(saturate(Wash), Color.a);
    }

    float Hatch = 1.0f - smoothstep(0.07f, 0.18f, abs(frac((FilmPixel.x + FilmPixel.y) / 7.0f + sin((FilmPixel.x - FilmPixel.y) * 0.06f) * 0.06f) - 0.5f));
    float Cross = 1.0f - smoothstep(0.06f, 0.18f, abs(frac((FilmPixel.x - FilmPixel.y) / 4.75f + sin((FilmPixel.x + FilmPixel.y) * 0.06f) * 0.06f) - 0.5f));
    float Deep = 0.50f * (1.0f - smoothstep(0.10f, 0.22f, Luma));
    float Ink = max(smoothstep(0.04f, 0.22f, Edge),
        max(Deep, max(Hatch * (1.0f - smoothstep(0.64f, 0.76f, Luma)), Cross * (1.0f - smoothstep(0.34f, 0.46f, Luma)))));
    return float4(lerp(PhotoStyleSketchPaperColor(FilmPixel), pow(PhotoSketchGraphite, 1.0f / 2.2f), saturate(Ink)), Color.a);
}
