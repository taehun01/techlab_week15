#pragma once

#include "Math/Frustum.h"
#include "Render/StaticMeshData.h"

#include <span>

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
