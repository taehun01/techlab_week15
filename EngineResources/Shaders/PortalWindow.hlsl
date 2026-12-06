#pragma pack_matrix(row_major)

Texture2D<float4> DestinationColor : register(t0);
StructuredBuffer<float4> PhotoCutPlanes : register(t1);
SamplerState LinearClamp : register(s0);

cbuffer PortalWindowConstants : register(b0)
{
    float4x4 LocalToClip;
    float Radius;
    uint SegmentCount;
    float Expansion;
    uint Style;
    float IconRadius;
    float DestinationBlend;
    uint GrayscaleDestination;
    float CrtRollPhase;
    uint NoiseFrame;
    uint CutCount;
    float2 Padding;
};

struct FPortalVertex
{
    float4 Position : SV_POSITION;
    float4 ProjectedPosition : TEXCOORD0;
    float2 IconPosition : TEXCOORD1;
    float2 LocalPosition : TEXCOORD2;
};

// 원판을 메인 화면에 투영하고, 근평면 앞에서도 창을 그릴 수 있게 실제 깊이를 별도로 넘긴다.
FPortalVertex mainVS(uint VertexID : SV_VertexID)
{
    uint Corner = VertexID % 3;
    float Angle = (float(VertexID / 3 + Corner) - 1.0f) * (6.28318530718f / SegmentCount);
    float2 Point = Corner == 0 ? float2(0.0f, 0.0f) : float2(cos(Angle), sin(Angle));

    FPortalVertex Output;
    Output.LocalPosition = float2(-Point.y, Point.x) * Radius;
    Output.ProjectedPosition = mul(float4(Output.LocalPosition, 0.0f, 1.0f), LocalToClip);
    Output.Position = Output.ProjectedPosition;
    Output.Position.z = 0.0f;
    Output.IconPosition = float2(-Point.x, Point.y) * (Radius / IconRadius);
    return Output;
}

float BoxDistance(float2 P, float2 HalfSize)
{
    float2 Edge = abs(P) - HalfSize;
    return length(max(Edge, 0.0f)) + min(max(Edge.x, Edge.y), 0.0f);
}

float3 DrawLockScreen(float2 P)
{
    float2 Body = P - float2(0.0f, -0.21f);
    float Case = BoxDistance(Body, float2(0.25f, 0.18f)) - 0.046f;

    float2 Shackle = P - float2(0.0f, 0.24f);
    float Arc = max(abs(length(Shackle) - 0.19f) - 0.052f, -Shackle.y);
    float LeftLeg = BoxDistance(P - float2(-0.19f, 0.126f), float2(0.052f, 0.118f));
    float RightLeg = BoxDistance(P - float2(0.19f, 0.194f), float2(0.052f, 0.050f));
    float Lock = min(Case, min(Arc, min(LeftLeg, RightLeg)));

    float Hole = length(Body - float2(0.0f, 0.062f)) - 0.061f;
    float Stem = max(BoxDistance(Body + float2(0.0f, 0.055f), float2(0.069f, 0.078f)),
        abs(Body.x) - (0.038f - Body.y * 0.23f));
    Lock = max(Lock, -min(Hole, Stem));
    float Softness = max(fwidth(P.x), fwidth(P.y));
    float Icon = 1.0f - smoothstep(-Softness, Softness, Lock);
    return lerp(float3(0.028f, 0.031f, 0.034f), float3(0.79f, 0.81f, 0.82f), Icon);
}

// 창에 고정된 흑백 노이즈를 초당 24번 바꾸고 멀리서는 픽셀 대비를 줄인다.
float3 DrawNoSignal(float2 P)
{
    float2 Cells = (P * 0.5f + 0.5f) * 144.0f;
    uint2 Cell = asuint(int2(floor(Cells)));
    uint Noise = Cell.x * 1973u + Cell.y * 9277u + NoiseFrame * 26699u;
    Noise = (Noise ^ (Noise >> 16)) * 0x7feb352du;
    Noise = (Noise ^ (Noise >> 15)) * 0x846ca68bu;
    Noise ^= Noise >> 16;
    float Brightness = float(Noise & 255u) / 255.0f;
    float Gray = lerp(0.006f, 1.0f, Brightness * Brightness);
    float Footprint = max(fwidth(Cells.x), fwidth(Cells.y));
    Gray = lerp(Gray, 0.34f, smoothstep(0.75f, 2.0f, Footprint));
    return Gray.xxx;
}

// 사진 배치 영역에 들어가는 포탈 창 부분을 외장과 함께 잘라낸다.
void ApplyPhotoCuts(float2 LocalPosition)
{
    float4 Position = float4(LocalPosition, 0.0f, 1.0f);
    for (uint Cut = 0; Cut < CutCount; ++Cut)
    {
        float Distance = dot(PhotoCutPlanes[Cut * 6], Position);
        [unroll]
        for (uint Plane = 1; Plane < 6; ++Plane)
            Distance = min(Distance, dot(PhotoCutPlanes[Cut * 6 + Plane], Position));
        clip(0.001f - Distance);
    }
}

// 흑백 포탈 너머의 HDR 색은 원의 확장 진행률에 맞춰 원래 채도로 돌아온다.
float3 SampleDestinationColor(float2 UV)
{
    float3 Color = DestinationColor.Sample(LinearClamp, UV).rgb;
    if (GrayscaleDestination != 0)
    {
        const float Luminance = dot(Color, float3(0.2126f, 0.7152f, 0.0722f));
        Color = lerp(Luminance.xxx, Color, Expansion);
    }
    return Color;
}

// 포탈 평면 위의 샘플 위치를 바깥으로 밀어 화면 가장자리의 영상을 휘게 한다.
float2 GetCurvedDestinationUV(FPortalVertex Input, float Curvature)
{
    float4 ClipOffset = mul(float4(Input.LocalPosition, 0.0f, 0.0f), LocalToClip) * Curvature;
    // 비스듬히 볼 때 샘플 위치가 카메라 뒤로 넘어가지 않게 변위를 제한한다.
    float SafeOffset = min(1.0f, (0.5f * Input.ProjectedPosition.w) / max(-ClipOffset.w, 0.00001f));
    float4 CurvedClip = Input.ProjectedPosition + ClipOffset * SafeOffset;
    return CurvedClip.xy / CurvedClip.w * float2(0.5f, -0.5f) + 0.5f;
}

// 곡면을 따라 휘어진 픽셀 격자와 아래로 흐르는 세 개의 어두운 띠를 합성한다.
float3 ApplyCrtScreen(float3 Color, float2 ScreenPosition, float Strength)
{
    float2 ScreenUV = ScreenPosition * float2(0.5f, -0.5f) + 0.5f;
    float2 Cells = ScreenUV * float2(144.0f, 96.0f);
    float2 Footprint = fwidth(Cells);
    float2 EdgeDistance = abs(frac(Cells + 0.5f) - 0.5f);
    // 멀리서 격자 한 칸이 두 화면 픽셀보다 작아지면 격자를 지운다.
    float2 Grid = (1.0f - smoothstep(0.04f, 0.12f + Footprint * 0.5f, EdgeDistance))
        * (1.0f - smoothstep(0.25f, 0.5f, Footprint));
    float GridShade = (1.0f - Grid.x * 0.34f) * (1.0f - Grid.y * 0.20f);

    float BandDistance = abs(frac(ScreenUV.y * 3.0f - CrtRollPhase + 0.5f) - 0.5f);
    float Band = 1.0f - smoothstep(0.05f, 0.30f, BandDistance);
    float Shade = GridShade * (1.0f - Band * 0.32f);
    return Color * lerp(1.0f, Shade, Strength);
}

// 포탈 원판의 화면을 합성하고, 확장 중에는 원판을 화면 앞에 그린다.
float4 mainPS(FPortalVertex Input, out float Depth : SV_DEPTH) : SV_TARGET
{
    float3 NDC = Input.ProjectedPosition.xyz / Input.ProjectedPosition.w;
    clip(1.0f - NDC.z);
    Depth = Expansion > 0.0f ? 0.0f : max(NDC.z, 0.0f);
    float CrtStrength = 1.0f - smoothstep(0.25f, 1.0f, Expansion);
    float Curvature = 0.18f * saturate(dot(Input.IconPosition, Input.IconPosition)) * CrtStrength;
    float2 ScreenPosition = Input.IconPosition * (1.0f + Curvature);
    float3 Color;
    if (Style == 1)
    {
        Color = ApplyCrtScreen(DrawNoSignal(ScreenPosition), ScreenPosition, CrtStrength);
        ApplyPhotoCuts(Input.LocalPosition);
        return float4(Color, 1.0f);
    }
    else if (Style == 2)
    {
        Color = DrawLockScreen(ScreenPosition);
        if (DestinationBlend > 0.0f)
            Color = lerp(Color, SampleDestinationColor(GetCurvedDestinationUV(Input, Curvature)), DestinationBlend);
    }
    else
    {
        Color = SampleDestinationColor(GetCurvedDestinationUV(Input, Curvature));
    }
    return float4(ApplyCrtScreen(Color, ScreenPosition, CrtStrength), 1.0f);
}
