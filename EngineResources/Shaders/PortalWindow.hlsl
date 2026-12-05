#pragma pack_matrix(row_major)

Texture2D<float4> DestinationColor : register(t0);
SamplerState LinearClamp : register(s0);

cbuffer PortalWindowConstants : register(b0)
{
    float4x4 LocalToClip;
    float Radius;
    uint SegmentCount;
    float Foreground;
    uint Style;
    float IconRadius;
    float DestinationBlend;
    float2 Padding;
};

struct FPortalVertex
{
    float4 Position : SV_POSITION;
    float4 ProjectedPosition : TEXCOORD0;
    float2 IconPosition : TEXCOORD1;
};

// 원판을 메인 화면에 투영하고, 근평면 앞에서도 창을 그릴 수 있게 실제 깊이를 별도로 넘긴다.
FPortalVertex mainVS(uint VertexID : SV_VertexID)
{
    uint Corner = VertexID % 3;
    float Angle = (float(VertexID / 3 + Corner) - 1.0f) * (6.28318530718f / SegmentCount);
    float2 Point = Corner == 0 ? float2(0.0f, 0.0f) : float2(cos(Angle), sin(Angle));

    FPortalVertex Output;
    Output.ProjectedPosition = mul(float4(float2(-Point.y, Point.x) * Radius, 0.0f, 1.0f), LocalToClip);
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

float3 DrawLockScreen(float2 P, bool Unlocked)
{
    float2 Body = P - float2(0.0f, -0.21f);
    float Case = BoxDistance(Body, float2(0.25f, 0.18f)) - 0.046f;

    float2 Shackle = P - float2(0.0f, 0.24f);
    float Arc = max(abs(length(Shackle) - 0.19f) - 0.052f, -Shackle.y);
    float LeftLeg = BoxDistance(P - float2(-0.19f, 0.126f), float2(0.052f, 0.118f));
    float LegLength = Unlocked ? 0.050f : 0.118f;
    float RightLeg = BoxDistance(P - float2(0.19f, 0.244f - LegLength), float2(0.052f, LegLength));
    float Lock = min(Case, min(Arc, min(LeftLeg, RightLeg)));

    float Hole = length(Body - float2(0.0f, 0.062f)) - 0.061f;
    float Stem = max(BoxDistance(Body + float2(0.0f, 0.055f), float2(0.069f, 0.078f)),
        abs(Body.x) - (0.038f - Body.y * 0.23f));
    Lock = max(Lock, -min(Hole, Stem));
    float Softness = max(fwidth(P.x), fwidth(P.y));
    float Icon = 1.0f - smoothstep(-Softness, Softness, Lock);
    return lerp(float3(0.028f, 0.031f, 0.034f), float3(0.79f, 0.81f, 0.82f), Icon);
}

// 메인 화면과 같은 픽셀의 목적지 색을 읽고, 확장 중에는 원판을 화면 앞에 그린다.
float4 mainPS(FPortalVertex Input, out float Depth : SV_DEPTH) : SV_TARGET
{
    float3 NDC = Input.ProjectedPosition.xyz / Input.ProjectedPosition.w;
    clip(1.0f - NDC.z);
    Depth = Foreground > 0.0f ? 0.0f : max(NDC.z, 0.0f);
    float2 UV = NDC.xy * float2(0.5f, -0.5f) + 0.5f;
    if (Style != 0)
    {
        float3 LockScreen = DrawLockScreen(Input.IconPosition, Style == 2);
        if (DestinationBlend > 0.0f)
            LockScreen = lerp(LockScreen, DestinationColor.Sample(LinearClamp, UV).rgb, DestinationBlend);
        return float4(LockScreen, 1.0f);
    }
    return float4(DestinationColor.Sample(LinearClamp, UV).rgb, 1.0f);
}
