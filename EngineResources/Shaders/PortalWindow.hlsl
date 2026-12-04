#pragma pack_matrix(row_major)

Texture2D<float4> DestinationColor : register(t0);
SamplerState LinearClamp : register(s0);

cbuffer PortalWindowConstants : register(b0)
{
    float4x4 LocalToClip;
    float Radius;
    uint SegmentCount;
    float Foreground;
    float Padding;
};

struct FPortalVertex
{
    float4 Position : SV_POSITION;
    float4 ProjectedPosition : TEXCOORD0;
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
    return Output;
}

// 메인 화면과 같은 픽셀의 목적지 색을 읽고, 확장 중에는 원판을 화면 앞에 그린다.
float4 mainPS(FPortalVertex Input, out float Depth : SV_DEPTH) : SV_TARGET
{
    float3 NDC = Input.ProjectedPosition.xyz / Input.ProjectedPosition.w;
    clip(1.0f - NDC.z);
    Depth = Foreground > 0.0f ? 0.0f : max(NDC.z, 0.0f);
    float2 UV = NDC.xy * float2(0.5f, -0.5f) + 0.5f;
    return float4(DestinationColor.Sample(LinearClamp, UV).rgb, 1.0f);
}
