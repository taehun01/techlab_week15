#pragma once

#include "Math/Frustum.h"
#include "Render/StaticMeshData.h"
#include "Serialization/StructuredArchiveSlots.h"

#include <span>
#include <filesystem>
#include <memory>

enum class EMeshClipResult : uint8
{
	Empty,
	Captured,
	UnsupportedMesh
};

// Keeps the positive half-spaces of outward-wound, closed convex geometry.
// Tolerance is expressed in the same units as dot(Plane.Normal, Position) + Plane.Distance.
EMeshClipResult ClipClosedConvexMesh(const FStaticMeshData& Source, std::span<const FPlane> Planes, float Tolerance,
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot);

EMeshClipResult TestClosedConvexMeshVolume(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance);

enum class EMeshSubtractResult : uint8
{
	Unchanged,
	Removed,
	Subtracted,
	UnsupportedMesh,
	Failed
};

// Subtracts the intersection of the positive half-spaces from a closed convex source.
// Only Subtracted populates OutMesh. Disconnected remnants share one mesh.
EMeshSubtractResult SubtractVolumeFromClosedConvexMesh(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance, FStaticMeshData& OutMesh, int32& OutCutMaterialSlot);

// Clips a mesh surface, including compound or open geometry. No caps are generated.
EMeshSubtractResult SubtractVolumeFromMeshSurface(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance, FStaticMeshData& OutMesh);

EMeshClipResult ClipMeshSurfaceToVolume(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance, FStaticMeshData& OutMesh);

bool DoesMeshSurfaceIntersectVolume(const FStaticMeshData& Source, std::span<const FPlane> Planes, float Tolerance);

struct FMeshCutSolid;

enum class EMeshCutSolidInitError : uint8
{
	None,
	InvalidMeshData,
	NonFiniteVertex,
	DegenerateTriangle,
	OpenOrNonManifold,
	NonPositiveVolume,
	DecompositionFailed
};

struct FMeshCutSolidInitResult
{
	std::shared_ptr<const FMeshCutSolid> Solid;
	EMeshCutSolidInitError Error = EMeshCutSolidInitError::None;
	FString ErrorMessage;
	bool bUsedSingleConvexCell = false;

	bool IsValid() const { return Solid != nullptr && Error == EMeshCutSolidInitError::None; }
};

// Builds the initial solid of one source geometry on first use and shares it with every caller until
// the owner invalidates it after changing that geometry. Failures are kept with their reason as well.
class FMeshCutSolidCache
{
public:
	const FMeshCutSolidInitResult& GetOrCreate(const FStaticMeshData& Source);
	void Set(FMeshCutSolidInitResult InResult);
	void Invalidate();
	bool IsBuilt() const { return bBuilt; }

private:
	FMeshCutSolidInitResult Result;
	bool bBuilt = false;
};

// Maps an initialization failure to the cut result reported when no solid could be built.
EMeshSubtractResult GetMeshCutSolidInitSubtractResult(EMeshCutSolidInitError Error);

TArray<TArray<FVector>> GetMeshCutSolidConvexHulls(const FMeshCutSolid& Solid);
int32 GetMeshCutSolidCellCount(const FMeshCutSolid& Solid);

struct FMeshCutIntersection
{
	std::shared_ptr<const FMeshCutSolid> Solid;
	FStaticMeshData Mesh;
	int32 CutMaterialSlot = INDEX_NONE;
};

struct FMeshCutTiming
{
	double CellCutMs = 0.0;
	double BoundaryBuildMs = 0.0;
};

bool MeshCutSolidIntersectsVolume(const FMeshCutSolid& Solid, std::span<const FPlane> Planes, float Tolerance);
bool BuildMeshFromMeshCutSolid(const FMeshCutSolid& Solid, FStaticMeshData& OutMesh, int32& OutCutMaterialSlot);
std::shared_ptr<const FMeshCutSolid> CreateMeshCutSolidFromClosedConvexMesh(const FStaticMeshData& Source);
FMeshCutSolidInitResult CreateMeshCutSolidFromClosedMesh(const FStaticMeshData& Source);
bool SerializeMeshCutSolid(FStructuredArchive::FSlot Slot, std::shared_ptr<const FMeshCutSolid>& Solid);

uint64 ComputeMeshCutGeometryHash(const FStaticMeshData& Source);
bool SaveBakedMeshCutSolid(const std::filesystem::path& FilePath, const FMeshCutSolid& Solid, uint64 GeometryHash);
bool LoadBakedMeshCutSolid(const std::filesystem::path& FilePath, uint64 ExpectedGeometryHash,
	const FStaticMeshData& Source, std::shared_ptr<const FMeshCutSolid>& OutSolid);
bool PeekBakedMeshCutSolidHeader(const std::filesystem::path& FilePath, uint64 ExpectedGeometryHash,
	int32& OutCellCount, bool& OutIsStale);

// A successful cut returns the remaining convex cells together with their exterior mesh.
// Removed returns an empty solid. Other results leave the input solid untouched.
// If requested, the intersection is written only on Subtracted or Removed.
EMeshSubtractResult SubtractVolumeFromMeshCutSolid(const FMeshCutSolid& Current,
	std::span<const FPlane> Planes, float Tolerance, std::shared_ptr<const FMeshCutSolid>& OutSolid,
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot, FMeshCutIntersection* OutIntersection = nullptr,
	FMeshCutTiming* OutTiming = nullptr);

// Extracts the closed intersection inside Planes without computing or building any remainder geometry.
// Returns Subtracted when intersection geometry was extracted, Unchanged when disjoint, or Failed on error.
EMeshSubtractResult IntersectVolumeWithMeshCutSolid(const FMeshCutSolid& Current,
	std::span<const FPlane> Planes, float Tolerance, FMeshCutIntersection& OutIntersection,
	FMeshCutTiming* OutTiming = nullptr);

EMeshSubtractResult SubtractVolumeFromMeshCutSolid(const FStaticMeshData& Source, const FMeshCutSolid* Current,
	std::span<const FPlane> Planes, float Tolerance, std::shared_ptr<const FMeshCutSolid>& OutSolid,
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot, FMeshCutIntersection* OutIntersection = nullptr,
	FMeshCutTiming* OutTiming = nullptr);
