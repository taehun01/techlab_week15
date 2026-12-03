#pragma once

#include "Core/Types.h"

struct FLandscapeHeightfieldData;
struct FBox;
struct FRay;

namespace LandscapePicking
{
	// Optional CPU verification counters. No mesh, grid or acceleration cache is allocated.
	struct FTraceStats
	{
		int32 CellsTested = 0;
		int32 TrianglesTested = 0;
	};

	// Two-sided LOD 0 trace. Direction is NOT normalized; success strictly reduces
	// InOutT, failure leaves it unchanged. Bounds must enclose the supplied heightfield.
	bool TraceHeightfieldLocal(const FLandscapeHeightfieldData& Data, const FBox& Bounds,
	                          const FRay& Ray, float& InOutT, FTraceStats* Stats = nullptr);
}
