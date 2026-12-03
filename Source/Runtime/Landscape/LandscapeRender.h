#pragma once

#include "Core/Types.h"
#include "Containers/Array.h"
#include <unordered_map>
#include <cmath>

// Per-view values; never mutate a shared vertex factory while gathering views.
struct alignas(16) FLandscapeLODParameters
{
	float LOD = 0.0f;
	uint32 EdgeStitching = 1;
	float Padding[2]{};
	float NeighborLODs[4]{}; // -X, +X, -Y, +Y
};
static_assert(sizeof(FLandscapeLODParameters) == 32);

class FPrimitiveSceneProxy;
struct FLandscapeViewLODData
{
	struct FIdentity
	{
		uint32 ComponentUUID;
		// Retain the resource so a recycled allocation cannot match a stale snapshot.
		TSharedPtr<const void> Heightmap;
		uint32 GridKey;
		bool operator==(const FIdentity&) const = default;
	};
	std::unordered_map<const FPrimitiveSceneProxy*, FLandscapeLODParameters> Components;
	std::unordered_map<const FPrimitiveSceneProxy*, FIdentity> Identities;
};

struct ID3D11Device;
class FVertexBuffer;
class FIndexBuffer;

// UE Landscape와 같은 격자 좌표. 높이와 노멀은 이후 높이맵에서 읽는다.
struct FLandscapeVertex
{
	uint8 VertexX;
	uint8 VertexY;
	uint8 SubX;
	uint8 SubY;
};
static_assert(sizeof(FLandscapeVertex) == 4);

struct FLandscapeGridConfig
{
	int32 SubsectionSizeQuads = 63;
	int32 NumSubsections = 1;

	// 2^n - 1 quads, 컴포넌트당 1x1 또는 2x2 subsection.
	bool IsSupported() const { return SubsectionSizeQuads >= 7 && SubsectionSizeQuads <= 255 &&
		                              ((SubsectionSizeQuads + 1) & SubsectionSizeQuads) == 0 && (NumSubsections == 1 || NumSubsections == 2); }
	int32 GetComponentSizeQuads() const { return SubsectionSizeQuads * NumSubsections; }
	int32 GetNumLODs() const;
	uint32 GetKey() const { return (uint32(NumSubsections) << 16) | uint32(SubsectionSizeQuads); }
};

namespace LandscapeRender
{
	// Session-only debug settings, independently controlled for each viewport.
	struct FDebugOptions
	{
		bool bFreezeLOD = false;
		bool bMorphing = true;
		bool bEdgeStitching = true;
		uint64 FreezeRevision = 0;
	};
	FDebugOptions GetDebugOptions(const void* Scene, int32 ViewIndex);
	void SetDebugOptions(const void* Scene, int32 ViewIndex, FDebugOptions Options);
	// Scene이 사라질 때 호출한다. 남겨 두면 같은 주소에 생긴 새 Scene이 설정을 이어받는다.
	void ClearDebugOptions(const void* Scene);

	// CPU-only snapshot state. Scene/proxy/resource changes invalidate the whole table.
	struct FViewLODState
	{
		TSharedPtr<const FLandscapeViewLODData> Snapshot;
		const void* Scene = nullptr;
		uint64 FreezeRevision = 0;

		TSharedPtr<const FLandscapeViewLODData> Update(const void* InScene,
		    TSharedPtr<const FLandscapeViewLODData> Current, const FDebugOptions& Options, bool& bCaptured)
		{
			const bool bCompatible = Snapshot && Scene == InScene && Snapshot->Identities == Current->Identities;
			bCaptured = Options.bFreezeLOD && (!bCompatible || FreezeRevision != Options.FreezeRevision);
			if (!Options.bFreezeLOD || !bCompatible) Snapshot = std::move(Current);
			Scene = InScene;
			FreezeRevision = Options.FreezeRevision;
			if (Options.bMorphing && Options.bEdgeStitching) return Snapshot;
			auto Effective = MakeShared<FLandscapeViewLODData>(*Snapshot);
			for (auto& [Proxy, Params] : Effective->Components)
			{
				if (!Options.bMorphing)
				{
					Params.LOD = std::floor(Params.LOD);
					for (float& Neighbor : Params.NeighborLODs) Neighbor = std::floor(Neighbor);
				}
				Params.EdgeStitching = Options.bEdgeStitching ? 1u : 0u;
			}
			return Effective;
		}
	};
	// GPU 업로드 전의 임시 데이터. 실패하면 두 배열 모두 비운다.
	bool BuildGrid(const FLandscapeGridConfig& Config, TArray<FLandscapeVertex>& OutVertices, TArray<uint32>& OutIndices);
	bool BuildLODIndices(const FLandscapeGridConfig& Config, int32 LOD, TArray<uint32>& OutIndices);
	float SelectLOD(float ScreenSize, int32 NumLODs, int32 ForcedLOD = -1,
	                float LOD0ScreenSize = 0.5f, float LODDistribution = 2.0f);
}

// Shared logical grid. The vertex shader expands each LOD over the full subsection.
class FLandscapeSharedBuffers
{
public:
	~FLandscapeSharedBuffers();
	FLandscapeSharedBuffers(const FLandscapeSharedBuffers&) = delete;
	FLandscapeSharedBuffers& operator=(const FLandscapeSharedBuffers&) = delete;

	const FLandscapeGridConfig& GetConfig() const { return Config; }
	uint32 GetNumVertices() const { return NumVertices; }
	FVertexBuffer* GetVertexBuffer() const { return VertexBuffer.get(); }
	FIndexBuffer* GetIndexBuffer(int32 LOD = 0) const { return IndexBuffers[LOD].get(); }
	int32 GetNumLODs() const { return Config.GetNumLODs(); }

private:
	friend class FLandscapeSharedBufferCache;
	FLandscapeSharedBuffers() = default;
	FLandscapeGridConfig Config;
	uint32 NumVertices = 0;
	TUniquePtr<FVertexBuffer> VertexBuffer;
	TArray<TUniquePtr<FIndexBuffer>> IndexBuffers;
};

// FRenderDevice가 소유한다. 렌더 리소스 생성과 같은 스레드에서 사용한다.
// 캐시는 약한 참조만 가지며, 최종 사용자가 놓으면 GPU 버퍼도 해제된다.
class FLandscapeSharedBufferCache
{
public:
	explicit FLandscapeSharedBufferCache(ID3D11Device* InDevice) : Device(InDevice) {}
	TSharedPtr<const FLandscapeSharedBuffers> GetOrCreate(const FLandscapeGridConfig& Config = {});

private:
	// 소유하는 FRenderDevice보다 오래 사용하면 안 된다.
	ID3D11Device* Device;
	std::unordered_map<uint32, TWeakPtr<const FLandscapeSharedBuffers>> Entries;
};
