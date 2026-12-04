cbuffer RewindVhsConstants : register(b0)
{
    float2 InvSceneSize;
    float Strength;
    float TimeSeconds;
    float BandPhase;
    float3 Padding;
};

Texture2D<float4> SceneColor : register(t0);
SamplerState LinearClampSampler : register(s0);

float4 mainVS(uint VertexID : SV_VertexID) : SV_Position
{
    float2 UV = float2((VertexID << 1) & 2, VertexID & 2);
    return float4(UV * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float Noise(float2 Seed)
{
    float3 P = frac(float3(Seed.xyx) * 0.1031);
    P += dot(P, P.yzx + 33.33);
    return frac((P.x + P.y) * P.z);
}

float4 mainPS(float4 Position : SV_Position) : SV_Target
{
    float2 UV = Position.xy * InvSceneSize;
    float NoiseFrame = floor(TimeSeconds * 30.0);

    // Stagger the bands so quick rewind still shows tracking when one is off screen.
    float2 BandCenter = frac(BandPhase + float2(0.0, 0.5)) * 1.24 - 0.12;
    float2 Bands = 1.0 - smoothstep(0.012, 0.060, abs(UV.y - BandCenter));
    float Band = max(Bands.x, Bands.y * 0.65);
    float Row = floor(UV.y * 420.0);
    float RowNoise = Noise(float2(Row, NoiseFrame)) - 0.5;
    float Tear = Noise(float2(floor(Row * 0.34), NoiseFrame)) - 0.5;
    float Shift = Strength * (0.003 * RowNoise + Band * 0.032 * Tear);
    float Chroma = Strength * (0.00045 + Band * 0.0018);
    float2 ShiftedUV = UV + float2(Shift, 0.0);

    float4 Color = SceneColor.SampleLevel(LinearClampSampler, ShiftedUV, 0);
    Color.r = SceneColor.SampleLevel(LinearClampSampler, ShiftedUV + float2(Chroma, 0.0), 0).r;
    Color.b = SceneColor.SampleLevel(LinearClampSampler, ShiftedUV - float2(Chroma, 0.0), 0).b;

    float Grain = Noise(float2(floor(UV.x * 290.0) + NoiseFrame * 7.0, Row)) - 0.5;
    float Scanline = frac(UV.y * 310.0) < 0.28 ? -0.018 : 0.0;
    Color.rgb = saturate(Color.rgb + Strength * (Scanline + 0.033 * RowNoise + (0.043 + Band * 0.10) * Grain));
    return Color;
}
