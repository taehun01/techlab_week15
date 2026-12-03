#include "EnginePCH.h"
#include "LandscapeRender.h"

#include "Render/Buffer.h"
#include <cmath>

namespace
{
	// Accessed by console commands and view setup on the main thread.
	std::unordered_map<const void*, std::unordered_map<int32, LandscapeRender::FDebugOptions>> LandscapeDebugViews;
}

LandscapeRender::FDebugOptions LandscapeRender::GetDebugOptions(const void* Scene, int32 ViewIndex)
{
	const auto SceneIt = LandscapeDebugViews.find(Scene);
	if (SceneIt == LandscapeDebugViews.end()) return {};
	const auto It = SceneIt->second.find(ViewIndex);
	return It == SceneIt->second.end() ? FDebugOptions{} : It->second;
}

void LandscapeRender::SetDebugOptions(const void* Scene, int32 ViewIndex, FDebugOptions Options)
{
	const auto Previous = GetDebugOptions(Scene, ViewIndex);
	Options.FreezeRevision = Previous.FreezeRevision + (Previous.bFreezeLOD != Options.bFreezeLOD ? 1 : 0);
	LandscapeDebugViews[Scene][ViewIndex] = Options;
}

void LandscapeRender::ClearDebugOptions(const void* Scene)
{
	LandscapeDebugViews.erase(Scene);
}

int32 FLandscapeGridConfig::GetNumLODs() const
{
	if (!IsSupported())
		return 0;
	int32 Count = 0;
	for (int32 V = SubsectionSizeQuads + 1; V > 1; V >>= 1)
		++Count;
	return Count;
}

float LandscapeRender::SelectLOD(float ScreenSize, int32 NumLODs, int32 ForcedLOD,
                                float LOD0ScreenSize, float LODDistribution)
{
	if (NumLODs <= 1)
		return 0;
	if (ForcedLOD >= 0)
		return std::min(ForcedLOD, NumLODs - 1);
	const float Ratio = std::max(LOD0ScreenSize, 0.001f) / std::max(ScreenSize, 0.000001f);
	return std::clamp(std::log2(Ratio) / std::log2(std::max(LODDistribution, 1.01f)),
	                  0.0f, float(NumLODs - 1));
}

bool LandscapeRender::BuildLODIndices(const FLandscapeGridConfig& Config, int32 LOD, TArray<uint32>& OutIndices)
{
	OutIndices.Reset();
	if (!Config.IsSupported() || LOD < 0 || LOD >= Config.GetNumLODs())
		return false;
	const int32 Q = Config.SubsectionSizeQuads, V = Q + 1;
	const int32 CoarseQuads = (V >> LOD) - 1;
	// Logical LOD coordinates are stored at multiples of 2^LOD in the shared VB.
	// The shader maps [0, CoarseQuads] back to the full physical subsection.
	for (int32 SY = 0; SY < Config.NumSubsections; ++SY)
		for (int32 SX = 0; SX < Config.NumSubsections; ++SX)
		{
			const uint32 Base = (SY * Config.NumSubsections + SX) * V * V;
			auto Index = [&](int32 X, int32 Y)
			{
				return Base + uint32((Y << LOD) * V + (X << LOD));
			};
			auto Triangle = [&](uint32 A, uint32 B, uint32 C)
			{
				OutIndices.Add(A);
				OutIndices.Add(B);
				OutIndices.Add(C);
			};
			for (int32 Y = 0; Y < CoarseQuads; ++Y)
				for (int32 X = 0; X < CoarseQuads; ++X)
				{
					Triangle(Index(X, Y), Index(X + 1, Y), Index(X + 1, Y + 1));
					Triangle(Index(X, Y), Index(X + 1, Y + 1), Index(X, Y + 1));
				}
		}
	return true;
}

bool LandscapeRender::BuildGrid(const FLandscapeGridConfig& Config, TArray<FLandscapeVertex>& OutVertices, TArray<uint32>& OutIndices)
{
	OutVertices.Reset();
	OutIndices.Reset();
	if (!Config.IsSupported())
		return false;
	const int32 V = Config.SubsectionSizeQuads + 1;
	OutVertices.Reserve(V * V * Config.NumSubsections * Config.NumSubsections);
	for (int32 SY = 0; SY < Config.NumSubsections; ++SY)
		for (int32 SX = 0; SX < Config.NumSubsections; ++SX)
			for (int32 Y = 0; Y < V; ++Y)
				for (int32 X = 0; X < V; ++X)
					OutVertices.Add({uint8(X), uint8(Y), uint8(SX), uint8(SY)});
	return BuildLODIndices(Config, 0, OutIndices);
}

FLandscapeSharedBuffers::~FLandscapeSharedBuffers() = default;

TSharedPtr<const FLandscapeSharedBuffers> FLandscapeSharedBufferCache::GetOrCreate(const FLandscapeGridConfig& Config)
{
	if (!Config.IsSupported() || !Device)
		return nullptr;

	const uint32 Key = Config.GetKey();
	if (auto It = Entries.find(Key); It != Entries.end())
	{
		if (auto Existing = It->second.lock())
			return Existing;
		Entries.erase(It);
	}

	TArray<FLandscapeVertex> Vertices;
	TArray<uint32> Indices;
	if (!LandscapeRender::BuildGrid(Config, Vertices, Indices))
		return nullptr;

	TSharedPtr<FLandscapeSharedBuffers> Buffers(new FLandscapeSharedBuffers());
	Buffers->Config = Config;
	Buffers->NumVertices = Vertices.Num();
	D3D11_BUFFER_DESC VertexDesc{};
	VertexDesc.Usage = D3D11_USAGE_IMMUTABLE;
	VertexDesc.ByteWidth = uint32(Vertices.Num() * sizeof(FLandscapeVertex));
	VertexDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	Buffers->VertexBuffer = MakeUnique<FVertexBuffer>(Device, VertexDesc, uint32(sizeof(FLandscapeVertex)), Vertices.GetData());

	for (int32 LOD = 0; LOD < Config.GetNumLODs(); ++LOD)
	{
		if (!LandscapeRender::BuildLODIndices(Config, LOD, Indices))
			return nullptr;
		TArray<uint16> Compact;
		// Keep the reserved 0xffff index out of 16-bit draw calls.
		const bool Use16 = Vertices.Num() < 65536;
		if (Use16)
			for (uint32 I : Indices)
				Compact.Add(uint16(I));
		D3D11_BUFFER_DESC Desc{};
		Desc.Usage = D3D11_USAGE_IMMUTABLE;
		Desc.ByteWidth = uint32(Indices.Num() * (Use16 ? sizeof(uint16) : sizeof(uint32)));
		Desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
		auto Buffer = MakeUnique<FIndexBuffer>(Device, Desc, Indices.Num(),
		                                       Use16 ? static_cast<const void*>(Compact.GetData()) : static_cast<const void*>(Indices.GetData()),
		                                       Use16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT);
		if (!Buffers->VertexBuffer->GetBuffer() || !Buffer->GetBuffer())
			return nullptr;
		Buffers->IndexBuffers.Add(std::move(Buffer));
	}

	Entries.emplace(Key, Buffers);
	return Buffers;
}
