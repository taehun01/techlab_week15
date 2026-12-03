#include "EnginePCH.h"
#include "LandscapePicking.h"
#include "LandscapeDataAccess.h"
#include "Collision/Ray.h"
#include "Math/Box.h"

#include <algorithm>
#include <cmath>
#include <limits>

bool LandscapePicking::TraceHeightfieldLocal(const FLandscapeHeightfieldData& Data, const FBox& Bounds,
                                            const FRay& Ray, float& InOutT, FTraceStats* Stats)
{
	if (Stats) *Stats = {};
	if (!Data.IsValid()) return false;
	double Enter, Exit;
	if (!RayIntersectsAABBInterval(Ray, Bounds.Min, Bounds.Max, InOutT, Enter, Exit))
		return false;

	const int32 Count[2] = {Data.SizeX - 1, Data.SizeY - 1};
	int32 Cell[2], Step[2];
	double Next[2];
	for (int32 Axis = 0; Axis < 2; ++Axis)
	{
		const double Position = std::clamp(double(Ray.Origin[Axis]) + double(Ray.Direction[Axis]) * Enter,
		                                   0.0, double(Count[Axis]));
		Cell[Axis] = std::clamp(int32(std::floor(Position)), 0, Count[Axis] - 1);
		Step[Axis] = (Ray.Direction[Axis] > 0.0f) - (Ray.Direction[Axis] < 0.0f);
		const int32 Boundary = Cell[Axis] + (Step[Axis] > 0 ? 1 : 0);
		Next[Axis] = Step[Axis] == 0 ? std::numeric_limits<double>::infinity()
		    : (double(Boundary) - double(Ray.Origin[Axis])) / double(Ray.Direction[Axis]);
	}

	float NearestT = InOutT;
	bool bHit = false;
	// Each iteration crosses at least one grid line, including a zero-length
	// first interval when starting on a line and travelling in the negative direction.
	for (int64 Iteration = 0; Iteration < int64(Count[0]) + Count[1] + 3; ++Iteration)
	{
		const double CellExit = std::max(Enter, std::min({Next[0], Next[1], Exit}));
		int32 First[2], Last[2];
		for (int32 Axis = 0; Axis < 2; ++Axis)
		{
			const double A = double(Ray.Origin[Axis]) + double(Ray.Direction[Axis]) * Enter;
			const double B = double(Ray.Origin[Axis]) + double(Ray.Direction[Axis]) * CellExit;
			// Include cells touching either endpoint or a parallel grid line. This
			// conservative supercover also covers near-corner crossings without
			// an equality epsilon that could accidentally skip a thin interval.
			constexpr double GridTolerance = 2e-5;
			First[Axis] = std::clamp(int32(std::floor(std::clamp(std::min(A, B), 0.0, double(Count[Axis])) - GridTolerance)),
			                         0, Count[Axis] - 1);
			Last[Axis] = std::clamp(int32(std::floor(std::clamp(std::max(A, B), 0.0, double(Count[Axis])) + GridTolerance)),
			                        0, Count[Axis] - 1);
		}

		for (int32 Y = First[1]; Y <= Last[1]; ++Y)
			for (int32 X = First[0]; X <= Last[0]; ++X)
			{
				if (Stats) { ++Stats->CellsTested; Stats->TrianglesTested += 2; }
				const FVector V00 = LandscapeDataAccess::GetLocalVertex(Data, X, Y);
				const FVector V10 = LandscapeDataAccess::GetLocalVertex(Data, X + 1, Y);
				const FVector V01 = LandscapeDataAccess::GetLocalVertex(Data, X, Y + 1);
				const FVector V11 = LandscapeDataAccess::GetLocalVertex(Data, X + 1, Y + 1);
				auto TestTriangle = [&](const FVector& A, const FVector& B, const FVector& C)
				{
					float T;
					if (!RayIntersectsTriangle(Ray, A, B, C, T) || !std::isfinite(T) || T >= NearestT)
						return;
					// The triangle routine returns float T. Accept its rounding error
					// at interval ends, but not an intersection elsewhere on the ray.
					const double Tolerance = 8.0 * std::numeric_limits<float>::epsilon() *
					    std::max({1.0, std::abs(double(T)), std::abs(Enter), std::abs(CellExit)});
					if (double(T) < Enter - Tolerance || double(T) > CellExit + Tolerance)
						return;
					NearestT = T;
					bHit = true;
				};
				TestTriangle(V00, V10, V11);
				TestTriangle(V00, V11, V01);
			}

		const double EndTolerance = 8.0 * std::numeric_limits<float>::epsilon() *
		    std::max(1.0, std::abs(CellExit));
		if (CellExit >= Exit || (bHit && double(NearestT) < CellExit - EndTolerance))
			break;
		const bool bCrossX = Next[0] <= Next[1];
		const bool bCrossY = Next[1] <= Next[0];
		for (int32 Axis = 0; Axis < 2; ++Axis)
			if (Axis == 0 ? bCrossX : bCrossY)
			{
				Cell[Axis] += Step[Axis];
				const int32 Boundary = Cell[Axis] + (Step[Axis] > 0 ? 1 : 0);
				Next[Axis] = (double(Boundary) - double(Ray.Origin[Axis])) / double(Ray.Direction[Axis]);
			}
		if (Cell[0] < 0 || Cell[0] >= Count[0] || Cell[1] < 0 || Cell[1] >= Count[1])
			break;
		Enter = CellExit;
	}
	if (bHit) InOutT = NearestT;
	return bHit;
}
