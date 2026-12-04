Texture2D<float2> OutlineMask : register(t0);
Texture2D<float> SceneDepth : register(t1);

static const int2 Directions[8] = {
    int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1),
    int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1)
};

// 정점 버퍼 없이 뷰포트를 덮는 삼각형을 만든다.
float4 mainVS(uint VertexID : SV_VertexID) : SV_POSITION
{
    const float2 UV = float2((VertexID << 1) & 2, VertexID & 2);
    return float4(UV * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
}

// 보이는 오브젝트 경계의 안쪽에 화면 픽셀 단위로 외곽선을 그린다.
float4 mainPS(float4 Position : SV_POSITION) : SV_TARGET
{
    const int2 Pixel = int2(Position.xy);
    const float2 Mask = OutlineMask.Load(int3(Pixel, 0));
    const float ID = Mask.x;
    const float Thickness = Mask.y;
    if (ID == 0.0f || Thickness <= 0.0f)
        discard;

    uint Width, Height;
    OutlineMask.GetDimensions(Width, Height);
    const int2 LastPixel = int2(Width, Height) - 1;
    const float Depth = SceneDepth.Load(int3(Pixel, 0));
    const int Steps = (int)ceil(Thickness);
    const float3 Ink = float3(0.019f, 0.023f, 0.031f);
    float Coverage = 0.0f;

    // 가까운 경계부터 여덟 방향을 검사하고 1픽셀 미만 두께는 알파로 표현한다.
    [loop]
    for (int Step = 1; Step <= Steps; ++Step)
    {
        const float AxisCoverage = saturate(Thickness + 1.0f - Step);
        const float DiagonalCoverage = saturate(Thickness + 1.0f - Step * 1.41421356f);
        if (AxisCoverage <= Coverage)
            break;

        for (int Direction = 0; Direction < 8; ++Direction)
        {
            const float SampleCoverage = Direction < 4 ? AxisCoverage : DiagonalCoverage;
            if (SampleCoverage <= Coverage)
                continue;

            const int2 Neighbor = clamp(Pixel + Directions[Direction] * Step, int2(0, 0), LastPixel);
            const float NeighborID = OutlineMask.Load(int3(Neighbor, 0)).x;
            if (NeighborID == ID)
                continue;

            // 두 외곽선 머티리얼이 맞닿을 때는 카메라에 가까운 쪽에 선을 그린다.
            if (NeighborID != 0.0f)
            {
                const float NeighborDepth = SceneDepth.Load(int3(Neighbor, 0));
                if (Depth > NeighborDepth || (Depth == NeighborDepth && ID > NeighborID))
                    continue;
            }

            Coverage = SampleCoverage;
            if (Coverage >= 1.0f)
                return float4(Ink, 1.0f);
        }
    }

    if (Coverage <= 0.0f)
        discard;
    return float4(Ink, Coverage);
}
