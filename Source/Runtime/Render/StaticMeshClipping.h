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
