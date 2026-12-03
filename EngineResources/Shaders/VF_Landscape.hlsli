Texture2DArray<float4> LandscapeHeightmap : register(t16);
cbuffer LandscapeVertexParameters : register(b12)
{
    uint2 LandscapeSectionBase;
    uint2 LandscapeHeightmapSize;
    uint LandscapeSubsectionSizeQuads;
    uint LandscapeNumSubsections;
    uint LandscapeHeightmapLayer;
    uint LandscapeNumLODs;
};
cbuffer LandscapeLODParameters : register(b11)
{
    float LandscapeLOD;
    uint LandscapeEdgeStitching;
    float2 LandscapeLODPadding;
    float4 LandscapeNeighborLODs; // -X, +X, -Y, +Y
};

struct FVertexFactoryInput
{
    uint4 Grid : POSITION;
};

float LandscapeDecodeHeight(float4 Sample)
{
    uint2 HeightBytes = uint2(round(saturate(Sample.rg) * 255.0));
    return (float((HeightBytes.x << 8) | HeightBytes.y) - 32768.0) / 128.0;
}

float3 LandscapeLODPosition(uint2 Grid, uint2 Subsection, uint DrawLOD, uint TargetLOD)
{
    uint V = (LandscapeSubsectionSizeQuads + 1) >> TargetLOD;
    uint2 Coord = Grid >> (TargetLOD - DrawLOD);
    float Height = LandscapeDecodeHeight(LandscapeHeightmap.Load(
        int4(Subsection * V + Coord, LandscapeHeightmapLayer, TargetLOD)));
    float2 XY = float2(Coord) * (float(LandscapeSubsectionSizeQuads) / float(V - 1));
    return float3(XY, Height);
}

// Bilinear full-resolution normals at the morphed position, clamped to this tile.
float3 LandscapeNormal(float2 XY, uint2 Subsection)
{
    uint Q = LandscapeSubsectionSizeQuads;
    float2 P = clamp(XY, 0.0, float(Q));
    uint2 A = uint2(floor(P)), B = min(A + 1, Q);
    uint2 Base = Subsection * (Q + 1);
    float2 F = frac(P);
    float2 N00 = LandscapeHeightmap.Load(int4(Base + A, LandscapeHeightmapLayer, 0)).ba;
    float2 N10 = LandscapeHeightmap.Load(int4(Base + uint2(B.x, A.y), LandscapeHeightmapLayer, 0)).ba;
    float2 N01 = LandscapeHeightmap.Load(int4(Base + uint2(A.x, B.y), LandscapeHeightmapLayer, 0)).ba;
    float2 N11 = LandscapeHeightmap.Load(int4(Base + B, LandscapeHeightmapLayer, 0)).ba;
    float2 Nxy = lerp(lerp(N00, N10, F.x), lerp(N01, N11, F.x), F.y) * 2.0 - 1.0;
    return normalize(float3(Nxy, sqrt(saturate(1.0 - dot(Nxy, Nxy)))));
}

float3 LandscapePositionWithNeighbors(uint2 Grid, uint2 Subsection, uint BaseLOD, float OwnMorph)
{
    uint Q = ((LandscapeSubsectionSizeQuads + 1) >> BaseLOD) - 1;
    float LOD = float(BaseLOD);
    if (LandscapeEdgeStitching != 0)
    {
        if (Grid.x == 0 && Subsection.x == 0) LOD = max(LOD, LandscapeNeighborLODs.x);
        if (Grid.x == Q && Subsection.x + 1 == LandscapeNumSubsections) LOD = max(LOD, LandscapeNeighborLODs.y);
        if (Grid.y == 0 && Subsection.y == 0) LOD = max(LOD, LandscapeNeighborLODs.z);
        if (Grid.y == Q && Subsection.y + 1 == LandscapeNumSubsections) LOD = max(LOD, LandscapeNeighborLODs.w);
    }
    // The outer interpolation already applies OwnMorph. Remove that contribution
    // here so equal-level neighbors converge to max(own LOD, neighbor LOD), rather
    // than morphing the edge twice. The parent topology is evaluated at alpha 0.
    if ((uint)LOD == BaseLOD)
        LOD = float(BaseLOD) + saturate((frac(LOD) - OwnMorph) / max(1.0 - OwnMorph, 1e-8));
    uint Current = (uint)LOD;
    uint Next = min(Current + 1, LandscapeNumLODs - 1);
    float3 P0 = LandscapeLODPosition(Grid, Subsection, BaseLOD, Current);
    float3 P1 = LandscapeLODPosition(Grid, Subsection, BaseLOD, Next);
    return lerp(P0, P1, frac(LOD));
}

FVFIntermediates VF_GetIntermediates(FVertexFactoryInput Input, float4x4 World, float4x4 NormalMatrix)
{
    uint DrawLOD = (uint)LandscapeLOD;
    uint NextLOD = min(DrawLOD + 1, LandscapeNumLODs - 1);
    uint2 Grid = Input.Grid.xy >> DrawLOD;
    uint2 Subsection = Input.Grid.zw;
    // Apply edge rules independently to both topologies. A fine interior vertex
    // can collapse onto a coarse boundary, so checking only its original edge
    // membership would leave a jump when the index buffer changes.
    float3 P0 = LandscapePositionWithNeighbors(Grid, Subsection, DrawLOD, frac(LandscapeLOD));
    float3 P1 = LandscapePositionWithNeighbors(Grid >> (NextLOD - DrawLOD), Subsection, NextLOD, 0.0);
    float3 P = lerp(P0, P1, frac(LandscapeLOD));
    float3 N = LandscapeNormal(P.xy, Subsection);
    float3 T = float3(N.z, 0.0, -N.x);
    T = dot(T, T) > 1e-8 ? normalize(T) : float3(1, 0, 0);
    P.xy += float2(Subsection) * LandscapeSubsectionSizeQuads;
    float2 UV = (P.xy + float2(LandscapeSectionBase)) / float2(LandscapeHeightmapSize - 1);
    return VF_LocalToWorld(P, N, float4(T, 1), UV, float4(1, 1, 1, 1), World, NormalMatrix);
}
