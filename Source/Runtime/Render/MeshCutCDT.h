#pragma once

#include "Render/StaticMeshClipping.h"
#include "Render/StaticMeshData.h"

struct FMeshCutCDTFace
{
	TArray<FVertex> Vertices;
	int32 Section = 0;
	int32 Interface = 0;
};

struct FMeshCutCDTResult
{
	TArray<TArray<FMeshCutCDTFace>> Cells;
	float PositionTolerance = 0.0f;
	int32 NextInterface = 1;
	EMeshCutSolidInitError Error = EMeshCutSolidInitError::None;
	FString ErrorMessage;

	bool IsValid() const { return Error == EMeshCutSolidInitError::None && !Cells.IsEmpty(); }
};

// Preprocesses a closed mesh (welding seam vertices, removing degenerate triangles),
// runs TetGen 3D CDT, and greedily merges adjacent tetrahedra into larger convex cells.
FMeshCutCDTResult DecomposeClosedMeshWithCDT(const FStaticMeshData& Source);
