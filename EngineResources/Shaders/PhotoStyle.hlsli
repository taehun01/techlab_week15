static const float3 PhotoStyleLumaWeights = float3(0.2126f, 0.7152f, 0.0722f);
static const float3 PhotoSketchPaper = float3(0.955f, 0.935f, 0.890f);
static const float3 PhotoSketchGraphite = float3(0.032f, 0.030f, 0.028f);
static const float PhotoPixelCellSize = 7.0f;
static const float PhotoPixelColorSteps = 10.0f;
static const float PhotoPainterlySaturation = 1.34f;

// 2D 화면 좌표에서 0~1 범위의 고속 의사 난수를 생성한다.
float PhotoStyleHash12(float2 P)
{
    float3 P3 = frac(float3(P.xyx) * 0.1031f);
    P3 += dot(P3, P3.yzx + 33.33f);
    return frac((P3.x + P3.y) * P3.z);
}

// 뷰포트 높이에 비례한 픽셀 아트 셀 크기를 계산해 3D 메시와 배경판의 도트 격자를 맞춘다.
float PhotoStylePixelCellSizeForHeight(float ViewHeight)
{
    return max(2.0f, round(PhotoPixelCellSize * max(ViewHeight, 384.0f) / 768.0f));
}

static const float PhotoStyleBayerMatrix[16] = {
     0.0f,  8.0f,  2.0f, 10.0f,
    12.0f,  4.0f, 14.0f,  6.0f,
     3.0f, 11.0f,  1.0f,  9.0f,
    15.0f,  7.0f, 13.0f,  5.0f
};

// 4x4 Ordered Bayer 행렬에서 -0.5~0.5 범위의 디더링 오프셋을 반환한다.
float PhotoStyleBayer4x4(int2 Cell)
{
    const int X = Cell.x & 3;
    const int Y = Cell.y & 3;
    return (PhotoStyleBayerMatrix[Y * 4 + X] + 0.5f) / 16.0f - 0.5f;
}

// 은염 흑백 필름 특유의 S-커브 명암 대비와 미세 그레인을 적용한다.
float3 PhotoStyleApplyGrayscale(float3 Color, float2 PixelPos, bool bLinear)
{
    const float RawLuma = max(dot(Color, PhotoStyleLumaWeights), 0.0f);
    const float Perceived = bLinear ? pow(RawLuma, 1.0f / 2.2f) : RawLuma;
    const float Base = saturate(Perceived);
    const float Over = max(Perceived - 1.0f, 0.0f);
    float Curved = lerp(Base, Base * Base * (3.0f - 2.0f * Base), 0.55f);
    Curved = saturate((Curved - 0.5f) * 1.14f + 0.5f) + Over * 0.85f;
    const float Grain = (PhotoStyleHash12(floor(PixelPos * 0.5f)) - 0.5f) * 0.026f;
    const float FinalPerceived = max(Curved + Grain, 0.0f);
    const float OutLuma = bLinear ? pow(FinalPerceived, 2.2f) : saturate(FinalPerceived);
    return OutLuma * float3(0.985f, 0.992f, 1.010f);
}

// 인상파 회화의 따뜻한 명부/화사한 파스텔 암부 색온도 이동과 캔버스 직조 질감을 적용한다.
float3 PhotoStyleApplyPainterlyTone(float3 Color, float Brightness, float2 CanvasCoord, bool bLinear)
{
    const float WarmFactor = smoothstep(0.16f, 0.84f, saturate(Brightness));
    const float3 CoolShadow = float3(0.86f, 0.90f, 1.14f);
    const float3 WarmHighlight = float3(1.08f, 1.03f, 0.90f);
    float3 Tinted = Color * lerp(CoolShadow, WarmHighlight, WarmFactor);
    const float Luma = dot(Tinted, PhotoStyleLumaWeights);
    Tinted = max(lerp(Luma.xxx, Tinted, PhotoPainterlySaturation), 0.0f);
    const float Weave = sin(CanvasCoord.x * 0.85f) * sin(CanvasCoord.y * 1.25f) * 0.018f
        + (PhotoStyleHash12(floor(CanvasCoord * 0.35f)) - 0.5f) * 0.014f;
    Tinted = max(Tinted * (1.0f + Weave), 0.0f);
    return bLinear ? Tinted : saturate(Tinted);
}

// Bayer 4x4 디더링과 지각 공간 양자화로 레트로 픽셀 아트 팔레트를 만든다.
float3 PhotoStyleApplyPixelArt(float3 Color, int2 Cell, bool bLinear)
{
    float3 Working = bLinear ? sqrt(max(Color, 0.0f)) : max(Color, 0.0f);
    const float Luma = dot(Working, PhotoStyleLumaWeights);
    Working = max(lerp(Luma.xxx, Working, 1.12f), 0.0f);
    const float Dither = PhotoStyleBayer4x4(Cell) * 0.72f;
    const float3 Quantized = max(floor(Working * PhotoPixelColorSteps + Dither + 0.5f) / PhotoPixelColorSteps, 0.0f);
    return bLinear ? (Quantized * Quantized) : saturate(Quantized);
}

// 미세한 섬유 그레인이 들어간 스케치북 종이 색을 반환한다.
float3 PhotoStyleSketchPaperColor(float2 PixelPos)
{
    const float Fiber = (PhotoStyleHash12(floor(PixelPos * 0.5f)) - 0.5f) * 0.040f
        + sin(PixelPos.x * 0.35f + PixelPos.y * 0.12f) * 0.008f;
    return saturate(PhotoSketchPaper * (1.0f + Fiber));
}

// 파티클 스프라이트/트레일 픽셀 셰이더에서 포토 렌더 스타일(0~4)을 적용한다.
float4 PhotoStyleApplyParticle(float4 Color, float2 PixelPos, uint Style, bool bAdditive, float ViewHeight)
{
    if (Style == 0)
        return Color;

    const float MaxC = max(Color.r, max(Color.g, Color.b));
    const float Luma = dot(Color.rgb, PhotoStyleLumaWeights);
    const float EdgeMask = bAdditive ? smoothstep(0.0f, 0.02f, MaxC) : 1.0f;

    if (Style == 1)
    {
        Color.rgb = PhotoStyleApplyGrayscale(Color.rgb, PixelPos, true) * EdgeMask;
    }
    else if (Style == 2)
    {
        Color.rgb = PhotoStyleApplyPainterlyTone(Color.rgb, Luma, PixelPos * 0.85f, true);
    }
    else if (Style == 3)
    {
        if (bAdditive)
        {
            Color.rgb = PhotoStyleSketchPaperColor(PixelPos) * saturate(Luma * 1.15f) * EdgeMask;
        }
        else
        {
            const float Hatch = 1.0f - smoothstep(0.07f, 0.18f, abs(frac((PixelPos.x + PixelPos.y) / 7.0f) - 0.5f));
            Color.rgb = lerp(PhotoStyleSketchPaperColor(PixelPos), PhotoSketchGraphite, Hatch * (1.0f - smoothstep(0.64f, 0.76f, Luma)));
        }
    }
    else if (Style == 4)
    {
        const float PixelCellSize = PhotoStylePixelCellSizeForHeight(ViewHeight);
        const int2 PixelCell = int2(floor(PixelPos / PixelCellSize));
        Color.rgb = PhotoStyleApplyPixelArt(Color.rgb, PixelCell, true) * EdgeMask;
    }

    return Color;
}
