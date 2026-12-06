#include "EnginePCH.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Render/MeshCutCDT.h"
#include "Render/StaticMeshClipping.h"
#include "Serialization/MathSerialization.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <map>
#include <queue>
#include <tuple>
#include <vector>

namespace
{
using FPosition = std::tuple<float, float, float>;
using FEdge = std::pair<FPosition, FPosition>;

struct FEdgeUse
{
	int32 Count = 0;
	int32 Direction = 0;
};

struct FPolygon
{
	TArray<FVertex> Vertices;
	int32 Section = 0;
	// A split gives its two new faces opposite IDs; original faces have no ID.
	int32 Interface = 0;
};

FPosition PositionKey(const FVector& Point)
{
	return {Point.X, Point.Y, Point.Z};
}

double SignedDistance(const FPlane& Plane, const FVector& Point)
{
	return static_cast<double>(Plane.Normal.X) * Point.X + static_cast<double>(Plane.Normal.Y) * Point.Y +
		static_cast<double>(Plane.Normal.Z) * Point.Z + Plane.Distance;
}

void AddEdge(std::map<FEdge, FEdgeUse>& Edges, const FVector& From, const FVector& To)
{
	const FPosition A = PositionKey(From);
	const FPosition B = PositionKey(To);
	const bool bForward = A < B;
	FEdgeUse& Use = Edges[bForward ? FEdge(A, B) : FEdge(B, A)];
	++Use.Count;
	Use.Direction += bForward ? 1 : -1;
}

bool ReadPolygonsWithReason(const FStaticMeshData& Source, TArray<FPolygon>& Polygons,
	EMeshCutSolidInitError& OutError, FString& OutErrorMessage)
{
	OutError = EMeshCutSolidInitError::None;
	OutErrorMessage.clear();
	Polygons.Empty();

	FString Error;
	if (!Source.Validate(Error))
	{
		OutError = EMeshCutSolidInitError::InvalidMeshData;
		OutErrorMessage = std::move(Error);
		return false;
	}

	std::map<FEdge, FEdgeUse> Edges;
	const FVector Origin = Source.Vertices[Source.Indices[0]].Position;
	if (!std::isfinite(Origin.X) || !std::isfinite(Origin.Y) || !std::isfinite(Origin.Z))
	{
		OutError = EMeshCutSolidInitError::NonFiniteVertex;
		OutErrorMessage = "Mesh contains non-finite vertex position.";
		return false;
	}

	double SignedVolumeTimesSix = 0.0;
	uint32 NextIndex = 0;
	for (int32 SectionIndex = 0; SectionIndex < Source.Sections.Num(); ++SectionIndex)
	{
		const FStaticMeshSection& Section = Source.Sections[SectionIndex];
		if (Section.StartIndex != NextIndex || Section.IndexCount % 3 != 0 ||
			Section.IndexCount > static_cast<uint32>(Source.Indices.Num()) - NextIndex)
		{
			OutError = EMeshCutSolidInitError::InvalidMeshData;
			OutErrorMessage = "Mesh sections are not contiguous triangle ranges.";
			return false;
		}
		NextIndex += Section.IndexCount;
		for (uint32 Index = Section.StartIndex; Index < NextIndex; Index += 3)
		{
			const FVertex& A = Source.Vertices[Source.Indices[Index]];
			const FVertex& B = Source.Vertices[Source.Indices[Index + 1]];
			const FVertex& C = Source.Vertices[Source.Indices[Index + 2]];
			for (const FVertex* Corner : {&A, &B, &C})
			{
				const FVector& P = Corner->Position;
				if (!std::isfinite(P.X) || !std::isfinite(P.Y) || !std::isfinite(P.Z))
				{
					OutError = EMeshCutSolidInitError::NonFiniteVertex;
					OutErrorMessage = "Mesh contains non-finite vertex position.";
					return false;
				}
			}
			if (FVector::Cross(B.Position - A.Position, C.Position - A.Position).SizeSquared() == 0.0f)
			{
				OutError = EMeshCutSolidInitError::DegenerateTriangle;
				OutErrorMessage = "Mesh contains a degenerate zero-area triangle.";
				return false;
			}
			const double Ax = static_cast<double>(A.Position.X) - Origin.X;
			const double Ay = static_cast<double>(A.Position.Y) - Origin.Y;
			const double Az = static_cast<double>(A.Position.Z) - Origin.Z;
			const double Bx = static_cast<double>(B.Position.X) - Origin.X;
			const double By = static_cast<double>(B.Position.Y) - Origin.Y;
			const double Bz = static_cast<double>(B.Position.Z) - Origin.Z;
			const double Cx = static_cast<double>(C.Position.X) - Origin.X;
			const double Cy = static_cast<double>(C.Position.Y) - Origin.Y;
			const double Cz = static_cast<double>(C.Position.Z) - Origin.Z;
			SignedVolumeTimesSix += Ax * (By * Cz - Bz * Cy) + Ay * (Bz * Cx - Bx * Cz) + Az * (Bx * Cy - By * Cx);

			AddEdge(Edges, A.Position, B.Position);
			AddEdge(Edges, B.Position, C.Position);
			AddEdge(Edges, C.Position, A.Position);
			Polygons.Add({{A, B, C}, SectionIndex});
		}
	}

	const bool bClosedManifold = std::all_of(Edges.begin(), Edges.end(), [](const auto& Item) {
		return Item.second.Count == 2 && Item.second.Direction == 0;
	});
	if (!bClosedManifold)
	{
		OutError = EMeshCutSolidInitError::OpenOrNonManifold;
		OutErrorMessage = "Mesh is open or non-manifold.";
		return false;
	}
	if (!(SignedVolumeTimesSix > 0.0))
	{
		OutError = EMeshCutSolidInitError::NonPositiveVolume;
		OutErrorMessage = "Mesh has non-positive enclosed volume.";
		return false;
	}
	return true;
}

bool ReadPolygons(const FStaticMeshData& Source, TArray<FPolygon>& Polygons)
{
	EMeshCutSolidInitError UnusedError;
	FString UnusedMessage;
	return ReadPolygonsWithReason(Source, Polygons, UnusedError, UnusedMessage);
}

FVertex InterpolateEdge(const FVertex& A, const FVertex& B, double T)
{
	const auto Coordinate = [T](float First, float Second) {
		return static_cast<float>(First + (static_cast<double>(Second) - First) * T);
	};
	const float Alpha = static_cast<float>(T);
	FVertex Intersection;
	Intersection.Position = FVector(Coordinate(A.Position.X, B.Position.X), Coordinate(A.Position.Y, B.Position.Y),
		Coordinate(A.Position.Z, B.Position.Z));
	Intersection.Normal = A.Normal + (B.Normal - A.Normal) * Alpha;
	Intersection.UV = A.UV + (B.UV - A.UV) * Alpha;
	Intersection.Color = A.Color + (B.Color - A.Color) * Alpha;
	return Intersection;
}

FVertex IntersectEdge(const FVertex& A, const FVertex& B, double DistanceA, double DistanceB)
{
	// A shared edge is evaluated in one direction, even across render seams.
	if (PositionKey(B.Position) < PositionKey(A.Position))
		return IntersectEdge(B, A, DistanceB, DistanceA);
	return InterpolateEdge(A, B, DistanceA / (DistanceA - DistanceB));
}

bool HasArea(const TArray<FVertex>& Vertices)
{
	for (int32 Index = 2; Index < Vertices.Num(); ++Index)
	{
		if (FVector::Cross(Vertices[Index - 1].Position - Vertices[0].Position,
			Vertices[Index].Position - Vertices[0].Position).SizeSquared() > 0.0f)
			return true;
	}
	return false;
}

FPolygon ClipPolygon(const FPolygon& Polygon, const FPlane& Plane, float Tolerance)
{
	FPolygon Result{{}, Polygon.Section, Polygon.Interface};
	const auto AddCorner = [&Result](const FVertex& Corner) {
		if (Result.Vertices.IsEmpty() || Result.Vertices.Last().Position != Corner.Position)
			Result.Vertices.Add(Corner);
	};
	const FVertex* Previous = &Polygon.Vertices.Last();
	double PreviousDistance = SignedDistance(Plane, Previous->Position);
	for (const FVertex& Current : Polygon.Vertices)
	{
		const double Distance = SignedDistance(Plane, Current.Position);
		if ((PreviousDistance < -Tolerance && Distance > Tolerance) ||
			(PreviousDistance > Tolerance && Distance < -Tolerance))
			AddCorner(IntersectEdge(*Previous, Current, PreviousDistance, Distance));
		if (Distance >= -Tolerance)
			AddCorner(Current);
		Previous = &Current;
		PreviousDistance = Distance;
	}
	if (Result.Vertices.Num() > 1 && Result.Vertices[0].Position == Result.Vertices.Last().Position)
		Result.Vertices.Pop();
	return Result;
}

bool AddCap(TArray<FPolygon>& Polygons, const FPlane& Plane, float Tolerance, int32 CapSection)
{
	std::map<FEdge, FEdgeUse> Edges;
	for (const FPolygon& Polygon : Polygons)
	{
		const FVertex* Previous = &Polygon.Vertices.Last();
		for (const FVertex& Current : Polygon.Vertices)
		{
			if (std::abs(SignedDistance(Plane, Previous->Position)) <= Tolerance &&
				std::abs(SignedDistance(Plane, Current.Position)) <= Tolerance)
				AddEdge(Edges, Previous->Position, Current.Position);
			Previous = &Current;
		}
	}

	// Reverse the exposed edges to give the cap the opposite winding at the seam.
	std::map<FPosition, FPosition> NextPoint;
	for (const auto& [Edge, Use] : Edges)
	{
		if (Use.Count == 2 && Use.Direction == 0)
			continue;
		if (Use.Count != 1 || !(Use.Direction > 0 ? NextPoint.emplace(Edge.second, Edge.first) :
			NextPoint.emplace(Edge.first, Edge.second)).second)
			return false;
	}
	if (NextPoint.size() < 3)
		return false;

	FPolygon Cap{{}, CapSection};
	const FVector Normal = -Plane.Normal.GetSafeNormal(0.0f);
	const FVector Axis = std::abs(Normal.Z) < 0.9f ? ZAxisVector : YAxisVector;
	const FVector U = FVector::Cross(Axis, Normal).GetSafeNormal();
	const FVector V = FVector::Cross(Normal, U);
	const FPosition Start = NextPoint.begin()->first;
	FPosition Current = Start;
	do
	{
		const auto Edge = NextPoint.find(Current);
		if (Edge == NextPoint.end())
			return false;
		const auto [X, Y, Z] = Current;
		FVertex& Corner = Cap.Vertices.Emplace_GetRef();
		Corner.Position = FVector(X, Y, Z);
		Corner.Normal = Normal;
		Corner.UV = FVector2(FVector::Dot(U, Corner.Position), FVector::Dot(V, Corner.Position)) * 0.01f;
		Current = Edge->second;
		NextPoint.erase(Edge);
	} while (Current != Start);
	if (!NextPoint.empty() || !HasArea(Cap.Vertices))
		return false;

	Polygons.Add(std::move(Cap));
	return true;
}

bool WritePolygon(const FPolygon& Polygon, FStaticMeshData& Mesh)
{
	const auto AddTriangle = [&Mesh](uint32 A, uint32 B, uint32 C) {
		Mesh.Indices.Add(A);
		Mesh.Indices.Add(B);
		Mesh.Indices.Add(C);
	};
	const uint32 First = Mesh.Vertices.Num();
	for (FVertex Corner : Polygon.Vertices)
	{
		Corner.Normal = Corner.Normal.GetSafeNormal();
		Mesh.Vertices.Add(Corner);
	}
	if (Polygon.Vertices.Num() == 3)
	{
		AddTriangle(First, First + 1, First + 2);
		return true;
	}

	// An interior fan vertex preserves every boundary segment, including collinear ones.
	FVertex Center;
	Center.Color = FVector4(0, 0, 0, 0);
	const float Weight = 1.0f / Polygon.Vertices.Num();
	for (const FVertex& Corner : Polygon.Vertices)
	{
		Center.Position += Corner.Position * Weight;
		Center.Normal += Corner.Normal * Weight;
		Center.UV = Center.UV + Corner.UV * Weight;
		Center.Color += Corner.Color * Weight;
	}
	Center.Normal = Center.Normal.GetSafeNormal();
	const uint32 CenterIndex = Mesh.Vertices.Add(Center);
	for (int32 Index = 0; Index < Polygon.Vertices.Num(); ++Index)
	{
		const int32 Next = (Index + 1) % Polygon.Vertices.Num();
		const FVector& A = Polygon.Vertices[Index].Position;
		const FVector& B = Polygon.Vertices[Next].Position;
		// Subtract along the short boundary edge first to avoid cancellation near a clip corner.
		if (FVector::Cross(B - A, Center.Position - A).SizeSquared() == 0.0f)
			return false;
		AddTriangle(First + Index, First + Next, CenterIndex);
	}
	return true;
}

enum class ESolidClip { Empty, Whole, Partial, Failed };

ESolidClip ClassifySolid(const TArray<FPolygon>& Polygons, const FPlane& Plane, float Tolerance)
{
	bool bInside = false;
	bool bOutside = false;
	for (const FPolygon& Polygon : Polygons)
		for (const FVertex& Vertex : Polygon.Vertices)
		{
			const double Distance = SignedDistance(Plane, Vertex.Position);
			bInside |= Distance > Tolerance;
			bOutside |= Distance < -Tolerance;
		}
	if (!bInside)
		return ESolidClip::Empty;
	return bOutside ? ESolidClip::Partial : ESolidClip::Whole;
}

ESolidClip ClipSolid(TArray<FPolygon>& Polygons, std::span<const FPlane> Planes, float Tolerance,
	int32 CapSection, TArray<FPolygon>* Exterior = nullptr)
{
	bool bCut = false;
	for (const FPlane& Plane : Planes)
	{
		const ESolidClip Side = ClassifySolid(Polygons, Plane, Tolerance);
		if (Side == ESolidClip::Empty)
			return ESolidClip::Empty;
		if (Side == ESolidClip::Whole)
			continue;

		TArray<FPolygon> Clipped;
		for (const FPolygon& Polygon : Polygons)
		{
			if (Exterior && Polygon.Section != CapSection &&
				std::any_of(Polygon.Vertices.begin(), Polygon.Vertices.end(), [&](const FVertex& Corner) {
					return SignedDistance(Plane, Corner.Position) < -Tolerance;
				}))
			{
				FPolygon Outside = ClipPolygon(Polygon, {-Plane.Normal, -Plane.Distance}, Tolerance);
				if (HasArea(Outside.Vertices))
					Exterior->Add(std::move(Outside));
			}
			FPolygon Kept = ClipPolygon(Polygon, Plane, Tolerance);
			if (HasArea(Kept.Vertices))
				Clipped.Add(std::move(Kept));
		}
		if (!AddCap(Clipped, Plane, Tolerance, CapSection))
			return ESolidClip::Failed;
		Polygons = std::move(Clipped);
		bCut = true;
	}

	return bCut ? ESolidClip::Partial : ESolidClip::Whole;
}

bool WritePolygons(const FStaticMeshData& Source, const TArray<FPolygon>& Polygons,
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot, bool bWriteCapSection = true)
{
	OutMesh.MaterialSlots = Source.MaterialSlots;
	const int32 CapSection = Source.Sections.Num();
	const int32 CutSlot = bWriteCapSection ? OutMesh.MaterialSlots.Add({"CutSurface"}) : INDEX_NONE;
	const int32 SectionCount = CapSection + (bWriteCapSection ? 1 : 0);
	for (int32 Section = 0; Section < SectionCount; ++Section)
	{
		const uint32 Start = OutMesh.Indices.Num();
		for (const FPolygon& Polygon : Polygons)
		{
			if (Polygon.Section != Section)
				continue;
			if (!WritePolygon(Polygon, OutMesh))
			{
				OutMesh = {};
				OutCutMaterialSlot = INDEX_NONE;
				return false;
			}
		}
		const uint32 Count = OutMesh.Indices.Num() - Start;
		if (Count == 0)
			continue;
		const uint32 MaterialSlot = Section == CapSection ? static_cast<uint32>(CutSlot) : Source.Sections[Section].MaterialSlotIndex;
		OutMesh.Sections.Add({Start, Count, MaterialSlot});
		if (Section == CapSection)
			OutCutMaterialSlot = CutSlot;
	}
	if (OutMesh.Vertices.IsEmpty())
		return false;
	OutMesh.AABB = {OutMesh.Vertices[0].Position, OutMesh.Vertices[0].Position};
	for (const FVertex& Vertex : OutMesh.Vertices)
		OutMesh.AABB.Expand({Vertex.Position, Vertex.Position});
	FString Error;
	if (!OutMesh.Validate(Error))
	{
		OutMesh = {};
		OutCutMaterialSlot = INDEX_NONE;
		return false;
	}
	OutMesh.BuildTangentSpace();
	return true;
}

bool ComputePolygonPlane(const FPolygon& Face, double& OutNx, double& OutNy, double& OutNz, double& OutD)
{
	const int32 Count = Face.Vertices.Num();
	if (Count < 3)
		return false;

	const FVector& Ref = Face.Vertices[0].Position;
	double Nx = 0.0;
	double Ny = 0.0;
	double Nz = 0.0;
	for (int32 i = 0; i < Count; ++i)
	{
		const FVector& P0 = Face.Vertices[i].Position;
		const FVector& P1 = Face.Vertices[(i + 1) % Count].Position;
		const double X0 = static_cast<double>(P0.X) - Ref.X;
		const double Y0 = static_cast<double>(P0.Y) - Ref.Y;
		const double Z0 = static_cast<double>(P0.Z) - Ref.Z;
		const double X1 = static_cast<double>(P1.X) - Ref.X;
		const double Y1 = static_cast<double>(P1.Y) - Ref.Y;
		const double Z1 = static_cast<double>(P1.Z) - Ref.Z;
		Nx += (Y0 - Y1) * (Z0 + Z1);
		Ny += (Z0 - Z1) * (X0 + X1);
		Nz += (X0 - X1) * (Y0 + Y1);
	}
	const double Len = std::sqrt(Nx * Nx + Ny * Ny + Nz * Nz);
	if (!(Len > 0.0))
		return false;
	OutNx = Nx / Len;
	OutNy = Ny / Len;
	OutNz = Nz / Len;
	OutD = -(OutNx * Ref.X + OutNy * Ref.Y + OutNz * Ref.Z);
	return true;
}

bool IsConvex(const TArray<FPolygon>& Polygons, float Tolerance)
{
	std::map<FPosition, FVector> UniqueMap;
	for (const FPolygon& Polygon : Polygons)
		for (const FVertex& Corner : Polygon.Vertices)
			UniqueMap.try_emplace(PositionKey(Corner.Position), Corner.Position);

	std::vector<FVector> UniquePoints;
	UniquePoints.reserve(UniqueMap.size());
	for (const auto& Entry : UniqueMap)
		UniquePoints.push_back(Entry.second);

	for (const FPolygon& Face : Polygons)
	{
		double Nx = 0.0, Ny = 0.0, Nz = 0.0, D = 0.0;
		if (!ComputePolygonPlane(Face, Nx, Ny, Nz, D))
			continue;
		for (const FVector& Point : UniquePoints)
		{
			const double Dist = Nx * Point.X + Ny * Point.Y + Nz * Point.Z + D;
			if (Dist > Tolerance)
				return false;
		}
	}
	return true;
}

float GetPositionTolerance(const TArray<FPolygon>& Polygons)
{
	float Extent = 0.0f;
	const FVector Origin = Polygons[0].Vertices[0].Position;
	for (const FPolygon& Polygon : Polygons)
		for (const FVertex& Corner : Polygon.Vertices)
			Extent = std::max(Extent, (Corner.Position - Origin).Size());
	return Extent * std::numeric_limits<float>::epsilon() * 4.0f;
}

bool IsValidCutVolume(std::span<const FPlane> Planes, float Tolerance)
{
	return std::isfinite(Tolerance) && Tolerance > 0.0f && !Planes.empty() &&
		std::all_of(Planes.begin(), Planes.end(), [](const FPlane& Plane) {
			const float LengthSquared = Plane.Normal.SizeSquared();
			return std::isfinite(Plane.Distance) && std::isfinite(LengthSquared) && LengthSquared > 0.0f;
		});
}

// Later splits can add vertices along earlier outside edges. Insert those positions on
// both sides before triangulation, then verify the resulting directed boundary edges.
bool ConformBoundary(TArray<FPolygon>& Polygons, float Tolerance, bool bAllowSharedEdges = false)
{
	std::map<FEdge, FEdgeUse> InitialEdges;
	for (const FPolygon& Polygon : Polygons)
	{
		for (int32 Index = 0; Index < Polygon.Vertices.Num(); ++Index)
		{
			const FVector& A = Polygon.Vertices[Index].Position;
			const FVector& B = Polygon.Vertices[(Index + 1) % Polygon.Vertices.Num()].Position;
			if ((B - A).SizeSquared() <= 0.0f)
				return false;
			AddEdge(InitialEdges, A, B);
		}
	}
	if (std::all_of(InitialEdges.begin(), InitialEdges.end(), [bAllowSharedEdges](const auto& Item) {
			return (Item.second.Count == 2 || bAllowSharedEdges) && Item.second.Direction == 0;
		}))
	{
		return true;
	}

	std::map<FPosition, FVector> Positions;
	for (const FPolygon& Polygon : Polygons)
		for (const FVertex& Corner : Polygon.Vertices)
			Positions.try_emplace(PositionKey(Corner.Position), Corner.Position);

	std::vector<FVector> SortedPositions;
	SortedPositions.reserve(Positions.size());
	for (const auto& Entry : Positions)
		SortedPositions.push_back(Entry.second);
	std::sort(SortedPositions.begin(), SortedPositions.end(), [](const FVector& L, const FVector& R) {
		return L.X < R.X;
	});

	std::map<FEdge, FEdgeUse> Edges;
	for (FPolygon& Polygon : Polygons)
	{
		TArray<FVertex> Conformed;
		for (int32 Index = 0; Index < Polygon.Vertices.Num(); ++Index)
		{
			const FVertex& A = Polygon.Vertices[Index];
			const FVertex& B = Polygon.Vertices[(Index + 1) % Polygon.Vertices.Num()];
			const FVector Direction = B.Position - A.Position;
			const float LengthSquared = Direction.SizeSquared();
			if (LengthSquared <= 0.0f)
				return false;

			Conformed.Add(A);
			const FPosition KeyA = PositionKey(A.Position);
			const FPosition KeyB = PositionKey(B.Position);
			const FEdge EdgeKey = KeyA < KeyB ? FEdge(KeyA, KeyB) : FEdge(KeyB, KeyA);
			const auto EdgeIt = InitialEdges.find(EdgeKey);
			if (EdgeIt != InitialEdges.end() && EdgeIt->second.Count == 2 && EdgeIt->second.Direction == 0)
				continue;

			const float MinX = std::min(A.Position.X, B.Position.X) - Tolerance;
			const float MaxX = std::max(A.Position.X, B.Position.X) + Tolerance;
			const float MinY = std::min(A.Position.Y, B.Position.Y) - Tolerance;
			const float MaxY = std::max(A.Position.Y, B.Position.Y) + Tolerance;
			const float MinZ = std::min(A.Position.Z, B.Position.Z) - Tolerance;
			const float MaxZ = std::max(A.Position.Z, B.Position.Z) + Tolerance;
			auto It = std::lower_bound(SortedPositions.begin(), SortedPositions.end(), MinX,
				[](const FVector& Point, float Value) { return Point.X < Value; });

			std::map<float, FVector> Interior;
			for (; It != SortedPositions.end() && It->X <= MaxX; ++It)
			{
				const FVector& Point = *It;
				if (Point.Y < MinY || Point.Y > MaxY || Point.Z < MinZ || Point.Z > MaxZ)
					continue;
				if (Point == A.Position || Point == B.Position)
					continue;
				const FVector Offset = Point - A.Position;
				const float Alpha = FVector::Dot(Offset, Direction) / LengthSquared;
				if (Alpha > 0.0f && Alpha < 1.0f &&
					(Offset - Direction * Alpha).SizeSquared() <= Tolerance * Tolerance &&
					!Interior.emplace(Alpha, Point).second)
					return false;
			}
			for (const auto& [Alpha, Point] : Interior)
			{
				FVertex Corner = InterpolateEdge(A, B, Alpha);
				Corner.Position = Point;
				Conformed.Add(Corner);
			}
		}
		for (int32 Index = 0; Index < Conformed.Num(); ++Index)
			AddEdge(Edges, Conformed[Index].Position, Conformed[(Index + 1) % Conformed.Num()].Position);
		Polygon.Vertices = std::move(Conformed);
	}
	return std::all_of(Edges.begin(), Edges.end(), [bAllowSharedEdges](const auto& Item) {
		// Two cut openings can share an edge without sharing a face.
		return (Item.second.Count == 2 || bAllowSharedEdges) && Item.second.Direction == 0;
	});
}
}

EMeshClipResult ClipClosedConvexMesh(const FStaticMeshData& Source, std::span<const FPlane> Planes, float Tolerance,
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot)
{
	OutMesh = {};
	OutCutMaterialSlot = INDEX_NONE;
	TArray<FPolygon> Polygons;
	if (!ReadPolygons(Source, Polygons))
		return EMeshClipResult::UnsupportedMesh;

	switch (ClipSolid(Polygons, Planes, Tolerance, Source.Sections.Num()))
	{
	case ESolidClip::Empty:
		return EMeshClipResult::Empty;
	case ESolidClip::Whole:
		OutMesh.Vertices = Source.Vertices;
		OutMesh.Indices = Source.Indices;
		OutMesh.Sections = Source.Sections;
		OutMesh.MaterialSlots = Source.MaterialSlots;
		OutMesh.AABB = Source.AABB;
		return EMeshClipResult::Captured;
	case ESolidClip::Partial:
		if (WritePolygons(Source, Polygons, OutMesh, OutCutMaterialSlot))
			return EMeshClipResult::Captured;
		break;
	case ESolidClip::Failed:
		break;
	}
	return EMeshClipResult::UnsupportedMesh;
}

EMeshClipResult TestClosedConvexMeshVolume(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance)
{
	TArray<FPolygon> Polygons;
	if (!ReadPolygons(Source, Polygons))
		return EMeshClipResult::UnsupportedMesh;

	const ESolidClip Result = ClipSolid(Polygons, Planes, Tolerance, Source.Sections.Num());
	if (Result == ESolidClip::Empty)
		return EMeshClipResult::Empty;
	if (Result == ESolidClip::Failed)
		return EMeshClipResult::UnsupportedMesh;
	return EMeshClipResult::Captured;
}

EMeshSubtractResult SubtractVolumeFromClosedConvexMesh(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance, FStaticMeshData& OutMesh, int32& OutCutMaterialSlot)
{
	OutMesh = {};
	OutCutMaterialSlot = INDEX_NONE;
	if (!IsValidCutVolume(Planes, Tolerance))
		return EMeshSubtractResult::Failed;

	TArray<FPolygon> Intersection;
	if (!ReadPolygons(Source, Intersection))
		return EMeshSubtractResult::UnsupportedMesh;
	const float PositionTolerance = GetPositionTolerance(Intersection);
	if (!IsConvex(Intersection, PositionTolerance))
		return EMeshSubtractResult::UnsupportedMesh;

	const int32 CapSection = Source.Sections.Num();
	TArray<FPolygon> Exterior;
	switch (ClipSolid(Intersection, Planes, Tolerance, CapSection, &Exterior))
	{
	case ESolidClip::Empty:
		return EMeshSubtractResult::Unchanged;
	case ESolidClip::Whole:
		return EMeshSubtractResult::Removed;
	case ESolidClip::Failed:
		return EMeshSubtractResult::Failed;
	case ESolidClip::Partial:
		break;
	}

	for (FPolygon& Polygon : Intersection)
	{
		if (Polygon.Section != CapSection)
			continue;
		std::reverse(Polygon.Vertices.begin(), Polygon.Vertices.end());
		for (FVertex& Corner : Polygon.Vertices)
			Corner.Normal = -Corner.Normal;
		Exterior.Add(std::move(Polygon));
	}

	FStaticMeshData Result;
	int32 CutSlot = INDEX_NONE;
	if (!ConformBoundary(Exterior, PositionTolerance) ||
		!WritePolygons(Source, Exterior, Result, CutSlot))
		return EMeshSubtractResult::Failed;
	OutMesh = std::move(Result);
	OutCutMaterialSlot = CutSlot;
	return EMeshSubtractResult::Subtracted;
}

namespace
{
void AppendSurfaceCutCaps(const TArray<FPolygon>& RemovedInside, std::span<const FPlane> Planes,
	float Tolerance, TArray<FPolygon>& OutRemaining);
}

EMeshSubtractResult SubtractVolumeFromMeshSurface(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance, FStaticMeshData& OutMesh)
{
	OutMesh = {};
	FString Error;
	if (!IsValidCutVolume(Planes, Tolerance) || !Source.Validate(Error))
		return EMeshSubtractResult::Failed;

	TArray<FPolygon> Remaining;
	TArray<FPolygon> RemovedInside;
	bool bCut = false;
	uint32 NextIndex = 0;
	for (int32 SectionIndex = 0; SectionIndex < Source.Sections.Num(); ++SectionIndex)
	{
		const FStaticMeshSection& Section = Source.Sections[SectionIndex];
		if (Section.StartIndex != NextIndex || Section.IndexCount % 3 != 0)
			return EMeshSubtractResult::Failed;
		NextIndex += Section.IndexCount;
		for (uint32 Index = Section.StartIndex; Index < NextIndex; Index += 3)
		{
			FPolygon Triangle{{Source.Vertices[Source.Indices[Index]], Source.Vertices[Source.Indices[Index + 1]],
				Source.Vertices[Source.Indices[Index + 2]]}, SectionIndex};
			if (!HasArea(Triangle.Vertices))
				continue;

			FPolygon Inside = Triangle;
			TArray<FPolygon> Outside;
			for (const FPlane& Plane : Planes)
			{
				const FPlane Reverse{-Plane.Normal, -Plane.Distance};
				FPolygon Remainder = ClipPolygon(Inside, Reverse, 0.0f);
				if (HasArea(Remainder.Vertices))
					Outside.Add(std::move(Remainder));
				Inside = ClipPolygon(Inside, Plane, 0.0f);
				if (!HasArea(Inside.Vertices))
					break;
			}

			// Evaluate the final intersection so grazing cuts are independent of plane order.
			const bool bHasInterior = HasArea(Inside.Vertices) &&
				std::all_of(Planes.begin(), Planes.end(), [&](const FPlane& Plane) {
					return std::any_of(Inside.Vertices.begin(), Inside.Vertices.end(),
						[&](const FVertex& Vertex) { return SignedDistance(Plane, Vertex.Position) > Tolerance; });
				});
			if (bHasInterior)
			{
				bCut = true;
				RemovedInside.Add(std::move(Inside));
				for (FPolygon& Polygon : Outside)
					Remaining.Add(std::move(Polygon));
			}
			else
			{
				Remaining.Add(std::move(Triangle));
			}
		}
	}

	if (!bCut)
		return EMeshSubtractResult::Unchanged;
	if (Remaining.IsEmpty())
		return EMeshSubtractResult::Removed;
	AppendSurfaceCutCaps(RemovedInside, Planes, Tolerance, Remaining);
	int32 UnusedCutSlot = INDEX_NONE;
	return WritePolygons(Source, Remaining, OutMesh, UnusedCutSlot, false)
		? EMeshSubtractResult::Subtracted : EMeshSubtractResult::Failed;
}

// 메시 표면을 절두체 평면들의 양의 반공간 안쪽만 남기도록 절단한다.
EMeshClipResult ClipMeshSurfaceToVolume(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance, FStaticMeshData& OutMesh)
{
	OutMesh = {};
	FString Error;
	if (!IsValidCutVolume(Planes, Tolerance) || !Source.Validate(Error))
		return EMeshClipResult::UnsupportedMesh;

	TArray<FPolygon> Kept;
	uint32 NextIndex = 0;
	for (int32 SectionIndex = 0; SectionIndex < Source.Sections.Num(); ++SectionIndex)
	{
		const FStaticMeshSection& Section = Source.Sections[SectionIndex];
		if (Section.StartIndex != NextIndex || Section.IndexCount % 3 != 0)
			return EMeshClipResult::UnsupportedMesh;
		NextIndex += Section.IndexCount;
		for (uint32 Index = Section.StartIndex; Index < NextIndex; Index += 3)
		{
			FPolygon Inside{{Source.Vertices[Source.Indices[Index]], Source.Vertices[Source.Indices[Index + 1]],
				Source.Vertices[Source.Indices[Index + 2]]}, SectionIndex};
			if (!HasArea(Inside.Vertices))
				continue;

			for (const FPlane& Plane : Planes)
			{
				Inside = ClipPolygon(Inside, Plane, 0.0f);
				if (!HasArea(Inside.Vertices))
					break;
			}

			const bool bHasInterior = HasArea(Inside.Vertices) &&
				std::all_of(Planes.begin(), Planes.end(), [&](const FPlane& Plane) {
					return std::any_of(Inside.Vertices.begin(), Inside.Vertices.end(),
						[&](const FVertex& Vertex) { return SignedDistance(Plane, Vertex.Position) > Tolerance; });
				});
			if (bHasInterior)
				Kept.Add(std::move(Inside));
		}
	}

	if (Kept.IsEmpty())
		return EMeshClipResult::Empty;
	int32 UnusedCutSlot = INDEX_NONE;
	return WritePolygons(Source, Kept, OutMesh, UnusedCutSlot, false)
		? EMeshClipResult::Captured : EMeshClipResult::UnsupportedMesh;
}

// 메시 표면 삼각형 중 절두체 내부에 면적이 남는 부분이 있는지 검사한다.
bool DoesMeshSurfaceIntersectVolume(const FStaticMeshData& Source, std::span<const FPlane> Planes, float Tolerance)
{
	FString Error;
	if (!IsValidCutVolume(Planes, Tolerance) || !Source.Validate(Error))
		return false;

	uint32 NextIndex = 0;
	for (int32 SectionIndex = 0; SectionIndex < Source.Sections.Num(); ++SectionIndex)
	{
		const FStaticMeshSection& Section = Source.Sections[SectionIndex];
		if (Section.StartIndex != NextIndex || Section.IndexCount % 3 != 0)
			return false;
		NextIndex += Section.IndexCount;
		for (uint32 Index = Section.StartIndex; Index < NextIndex; Index += 3)
		{
			FPolygon Inside{{Source.Vertices[Source.Indices[Index]], Source.Vertices[Source.Indices[Index + 1]],
				Source.Vertices[Source.Indices[Index + 2]]}, SectionIndex};
			if (!HasArea(Inside.Vertices))
				continue;

			for (const FPlane& Plane : Planes)
			{
				Inside = ClipPolygon(Inside, Plane, 0.0f);
				if (!HasArea(Inside.Vertices))
					break;
			}

			const bool bHasInterior = HasArea(Inside.Vertices) &&
				std::all_of(Planes.begin(), Planes.end(), [&](const FPlane& Plane) {
					return std::any_of(Inside.Vertices.begin(), Inside.Vertices.end(),
						[&](const FVertex& Vertex) { return SignedDistance(Plane, Vertex.Position) > Tolerance; });
				});
			if (bHasInterior)
				return true;
		}
	}
	return false;
}

struct FMeshCutSolid
{
	TArray<TArray<FPolygon>> Cells;
	FStaticMeshData MaterialLayout;
	float PositionTolerance = 0.0f;
	int32 NextInterface = 1;
};

namespace
{
bool BuildMeshCutBoundary(const FMeshCutSolid& Solid, FStaticMeshData& OutMesh, int32& OutCutMaterialSlot)
{
	TArray<FPolygon> Boundary;
	std::map<std::pair<int32, std::vector<FPosition>>, const FPolygon*> Interfaces;
	for (const TArray<FPolygon>& Cell : Solid.Cells)
		for (const FPolygon& Face : Cell)
		{
			if (Face.Interface == 0)
			{
				Boundary.Add(Face);
				continue;
			}
			std::vector<FPosition> Corners;
			Corners.reserve(Face.Vertices.Num());
			for (const FVertex& Corner : Face.Vertices)
				Corners.push_back(PositionKey(Corner.Position));
			std::sort(Corners.begin(), Corners.end());
			const auto [Entry, Inserted] = Interfaces.try_emplace(
				std::make_pair(std::abs(Face.Interface), std::move(Corners)), &Face);
			if (!Inserted)
			{
				if (Entry->second->Interface != -Face.Interface)
					return false;
				Interfaces.erase(Entry);
			}
		}
	for (const auto& Entry : Interfaces)
		Boundary.Add(*Entry.second);

	return ConformBoundary(Boundary, Solid.PositionTolerance, true) &&
		WritePolygons(Solid.MaterialLayout, Boundary, OutMesh, OutCutMaterialSlot);
}
}

int32 GetMeshCutSolidCellCount(const FMeshCutSolid& Solid)
{
	return Solid.Cells.Num();
}

TArray<TArray<FVector>> GetMeshCutSolidConvexHulls(const FMeshCutSolid& Solid)
{
	TArray<TArray<FVector>> Hulls;
	for (const TArray<FPolygon>& Cell : Solid.Cells)
	{
		std::map<FPosition, FVector> Points;
		for (const FPolygon& Face : Cell)
			for (const FVertex& Corner : Face.Vertices)
				Points.try_emplace(PositionKey(Corner.Position), Corner.Position);
		auto& Hull = Hulls.Emplace_GetRef();
		for (const auto& Point : Points)
			Hull.Add(Point.second);
	}
	return Hulls;
}

bool MeshCutSolidIntersectsVolume(const FMeshCutSolid& Solid, std::span<const FPlane> Planes, float Tolerance)
{
	for (const TArray<FPolygon>& Cell : Solid.Cells)
	{
		TArray<FPolygon> Intersection = Cell;
		if (ClipSolid(Intersection, Planes, Tolerance, Solid.MaterialLayout.Sections.Num()) != ESolidClip::Empty)
			return true;
	}
	return false;
}

EMeshSubtractResult SubtractVolumeFromMeshCutSolid(const FMeshCutSolid& Current,
	std::span<const FPlane> Planes, float Tolerance, std::shared_ptr<const FMeshCutSolid>& OutSolid,
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot, FMeshCutIntersection* OutIntersection,
	FMeshCutTiming* OutTiming)
{
	OutMesh = {};
	OutCutMaterialSlot = INDEX_NONE;
	if (OutTiming)
		*OutTiming = {};
	if (!IsValidCutVolume(Planes, Tolerance))
		return EMeshSubtractResult::Failed;

	const uint64 CellCutStart = FPlatformTime::GetCycles64();
	if (!MeshCutSolidIntersectsVolume(Current, Planes, Tolerance))
	{
		if (OutTiming)
			OutTiming->CellCutMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - CellCutStart);
		return EMeshSubtractResult::Unchanged;
	}

	auto Remaining = std::make_shared<FMeshCutSolid>(Current);

	// Apply each plane to both sides of every shared face so that subdivisions match.
	// Cells inside every plane form the intersection; the rest form the remainder.
	const int32 CapSection = Remaining->MaterialLayout.Sections.Num();
	TArray<uint8> Inside;
	Inside.Init(1, Remaining->Cells.Num());
	for (const FPlane& Plane : Planes)
	{
		const int32 CellCount = Remaining->Cells.Num();
		for (int32 Index = 0; Index < CellCount; ++Index)
		{
			TArray<FPolygon>& Cell = Remaining->Cells[Index];
			const ESolidClip Side = ClassifySolid(Cell, Plane, Tolerance);
			if (Side == ESolidClip::Empty)
			{
				Inside[Index] = 0;
				continue;
			}
			if (Side == ESolidClip::Whole)
				continue;

			TArray<FPolygon> Outside = Cell;
			const FPlane Reverse{-Plane.Normal, -Plane.Distance};
			if (ClipSolid(Outside, {&Reverse, 1}, Tolerance, CapSection) != ESolidClip::Partial ||
				ClipSolid(Cell, {&Plane, 1}, Tolerance, CapSection) != ESolidClip::Partial)
				return EMeshSubtractResult::Failed;
			const int32 Interface = Remaining->NextInterface++;
			Cell.Last().Interface = Interface;
			Outside.Last().Interface = -Interface;
			Remaining->Cells.Add(std::move(Outside));
			Inside.Add(0);
		}
	}
	std::shared_ptr<FMeshCutSolid> Intersection;
	if (OutIntersection)
	{
		Intersection = std::make_shared<FMeshCutSolid>();
		Intersection->MaterialLayout = Remaining->MaterialLayout;
		Intersection->PositionTolerance = Remaining->PositionTolerance;
		Intersection->NextInterface = Remaining->NextInterface;
	}
	for (int32 Index = Inside.Num() - 1; Index >= 0; --Index)
		if (Inside[Index])
		{
			if (Intersection)
				Intersection->Cells.Add(std::move(Remaining->Cells[Index]));
			Remaining->Cells.RemoveAtSwap(Index);
		}
	const uint64 CellCutEnd = FPlatformTime::GetCycles64();

	const uint64 BoundaryStart = CellCutEnd;
	FMeshCutIntersection Captured;
	if (Intersection)
	{
		if (!BuildMeshCutBoundary(*Intersection, Captured.Mesh, Captured.CutMaterialSlot))
			return EMeshSubtractResult::Failed;
		Captured.Solid = std::move(Intersection);
	}
	FStaticMeshData Result;
	int32 CutSlot = INDEX_NONE;
	const bool bRemoved = Remaining->Cells.IsEmpty();
	if (!bRemoved && !BuildMeshCutBoundary(*Remaining, Result, CutSlot))
		return EMeshSubtractResult::Failed;
	const uint64 BoundaryEnd = FPlatformTime::GetCycles64();
	if (OutTiming)
	{
		OutTiming->CellCutMs = FPlatformTime::ToMilliseconds64(CellCutEnd - CellCutStart);
		OutTiming->BoundaryBuildMs = FPlatformTime::ToMilliseconds64(BoundaryEnd - BoundaryStart);
	}
	OutMesh = std::move(Result);
	OutCutMaterialSlot = CutSlot;
	OutSolid = std::move(Remaining);
	if (OutIntersection)
		*OutIntersection = std::move(Captured);
	return bRemoved ? EMeshSubtractResult::Removed : EMeshSubtractResult::Subtracted;
}

EMeshSubtractResult SubtractVolumeFromMeshCutSolid(const FStaticMeshData& Source, const FMeshCutSolid* Current,
	std::span<const FPlane> Planes, float Tolerance, std::shared_ptr<const FMeshCutSolid>& OutSolid,
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot, FMeshCutIntersection* OutIntersection,
	FMeshCutTiming* OutTiming)
{
	OutMesh = {};
	OutCutMaterialSlot = INDEX_NONE;
	if (OutTiming)
		*OutTiming = {};
	if (!IsValidCutVolume(Planes, Tolerance))
		return EMeshSubtractResult::Failed;

	if (Current)
		return SubtractVolumeFromMeshCutSolid(*Current, Planes, Tolerance, OutSolid, OutMesh, OutCutMaterialSlot,
			OutIntersection, OutTiming);

	const FMeshCutSolidInitResult Init = CreateMeshCutSolidFromClosedMesh(Source);
	if (!Init.IsValid())
		return GetMeshCutSolidInitSubtractResult(Init.Error);

	return SubtractVolumeFromMeshCutSolid(*Init.Solid, Planes, Tolerance, OutSolid, OutMesh, OutCutMaterialSlot,
		OutIntersection, OutTiming);
}

EMeshSubtractResult IntersectVolumeWithMeshCutSolid(const FMeshCutSolid& Current,
	std::span<const FPlane> Planes, float Tolerance, FMeshCutIntersection& OutIntersection,
	FMeshCutTiming* OutTiming)
{
	OutIntersection = {};
	if (OutTiming)
		*OutTiming = {};
	if (!IsValidCutVolume(Planes, Tolerance))
		return EMeshSubtractResult::Failed;

	const uint64 CellCutStart = FPlatformTime::GetCycles64();
	if (!MeshCutSolidIntersectsVolume(Current, Planes, Tolerance))
	{
		if (OutTiming)
			OutTiming->CellCutMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - CellCutStart);
		return EMeshSubtractResult::Unchanged;
	}

	auto Intersection = std::make_shared<FMeshCutSolid>();
	Intersection->MaterialLayout = Current.MaterialLayout;
	Intersection->PositionTolerance = Current.PositionTolerance;
	Intersection->NextInterface = Current.NextInterface;
	const int32 CapSection = Intersection->MaterialLayout.Sections.Num();

	for (const TArray<FPolygon>& Cell : Current.Cells)
	{
		TArray<FPolygon> Clipped = Cell;
		bool bKept = true;
		for (const FPlane& Plane : Planes)
		{
			const ESolidClip Side = ClassifySolid(Clipped, Plane, Tolerance);
			if (Side == ESolidClip::Empty)
			{
				bKept = false;
				break;
			}
			if (Side == ESolidClip::Whole)
				continue;
			if (ClipSolid(Clipped, {&Plane, 1}, Tolerance, CapSection) != ESolidClip::Partial)
				return EMeshSubtractResult::Failed;
		}
		if (bKept)
			Intersection->Cells.Add(std::move(Clipped));
	}
	const uint64 CellCutEnd = FPlatformTime::GetCycles64();
	if (Intersection->Cells.IsEmpty())
	{
		if (OutTiming)
			OutTiming->CellCutMs = FPlatformTime::ToMilliseconds64(CellCutEnd - CellCutStart);
		return EMeshSubtractResult::Unchanged;
	}

	const uint64 BoundaryStart = CellCutEnd;
	if (!BuildMeshCutBoundary(*Intersection, OutIntersection.Mesh, OutIntersection.CutMaterialSlot))
		return EMeshSubtractResult::Failed;
	const uint64 BoundaryEnd = FPlatformTime::GetCycles64();

	OutIntersection.Solid = std::move(Intersection);
	if (OutTiming)
	{
		OutTiming->CellCutMs = FPlatformTime::ToMilliseconds64(CellCutEnd - CellCutStart);
		OutTiming->BoundaryBuildMs = FPlatformTime::ToMilliseconds64(BoundaryEnd - BoundaryStart);
	}
	return EMeshSubtractResult::Subtracted;
}

const FMeshCutSolidInitResult& FMeshCutSolidCache::GetOrCreate(const FStaticMeshData& Source)
{
	if (!bBuilt)
	{
		Result = CreateMeshCutSolidFromClosedMesh(Source);
		bBuilt = true;
	}
	return Result;
}

void FMeshCutSolidCache::Set(FMeshCutSolidInitResult InResult)
{
	Result = std::move(InResult);
	bBuilt = true;
}

void FMeshCutSolidCache::Invalidate()
{
	Result = {};
	bBuilt = false;
}

EMeshSubtractResult GetMeshCutSolidInitSubtractResult(EMeshCutSolidInitError Error)
{
	return Error == EMeshCutSolidInitError::DecompositionFailed
		? EMeshSubtractResult::Failed
		: EMeshSubtractResult::UnsupportedMesh;
}

bool BuildMeshFromMeshCutSolid(const FMeshCutSolid& Solid, FStaticMeshData& OutMesh, int32& OutCutMaterialSlot)
{
	OutMesh = {};
	OutCutMaterialSlot = INDEX_NONE;
	return BuildMeshCutBoundary(Solid, OutMesh, OutCutMaterialSlot);
}

namespace
{
struct FSplitPlane
{
	double Nx = 0.0;
	double Ny = 0.0;
	double Nz = 0.0;
	double D = 0.0;
};

double SignedDistanceD(const FSplitPlane& Plane, const FVector& Point)
{
	return Plane.Nx * Point.X + Plane.Ny * Point.Y + Plane.Nz * Point.Z + Plane.D;
}

FVertex IntersectEdgeD(const FVertex& A, const FVertex& B, double DistanceA, double DistanceB)
{
	if (PositionKey(B.Position) < PositionKey(A.Position))
		return IntersectEdgeD(B, A, DistanceB, DistanceA);
	return InterpolateEdge(A, B, DistanceA / (DistanceA - DistanceB));
}

FPolygon ClipPolygonD(const FPolygon& Polygon, const FSplitPlane& Plane, float Tolerance)
{
	FPolygon Result{{}, Polygon.Section, Polygon.Interface};
	const auto AddCorner = [&Result](const FVertex& Corner) {
		if (Result.Vertices.IsEmpty() || Result.Vertices.Last().Position != Corner.Position)
			Result.Vertices.Add(Corner);
	};
	const FVertex* Previous = &Polygon.Vertices.Last();
	double PreviousDistance = SignedDistanceD(Plane, Previous->Position);
	for (const FVertex& Current : Polygon.Vertices)
	{
		const double Distance = SignedDistanceD(Plane, Current.Position);
		if ((PreviousDistance < -Tolerance && Distance > Tolerance) ||
			(PreviousDistance > Tolerance && Distance < -Tolerance))
			AddCorner(IntersectEdgeD(*Previous, Current, PreviousDistance, Distance));
		if (Distance >= -Tolerance)
			AddCorner(Current);
		Previous = &Current;
		PreviousDistance = Distance;
	}
	if (Result.Vertices.Num() > 1 && Result.Vertices[0].Position == Result.Vertices.Last().Position)
		Result.Vertices.Pop();
	return Result;
}

struct FCapPoint2D
{
	FPosition Key;
	FVector Pos3D;
	double U = 0.0;
	double V = 0.0;
};

struct FCapBasis
{
	FVector Normal;
	FVector UAxis;
	FVector VAxis;

	static FCapBasis FromNormal(double Nx, double Ny, double Nz)
	{
		FCapBasis Basis;
		Basis.Normal = FVector(static_cast<float>(Nx), static_cast<float>(Ny), static_cast<float>(Nz)).GetSafeNormal();
		const FVector Axis = std::abs(Basis.Normal.Z) < 0.9f ? ZAxisVector : YAxisVector;
		Basis.UAxis = FVector::Cross(Axis, Basis.Normal).GetSafeNormal();
		Basis.VAxis = FVector::Cross(Basis.Normal, Basis.UAxis).GetSafeNormal();
		return Basis;
	}

	void Project(const FVector& Pos, double& OutU, double& OutV) const
	{
		OutU = static_cast<double>(UAxis.X) * Pos.X + static_cast<double>(UAxis.Y) * Pos.Y +
			static_cast<double>(UAxis.Z) * Pos.Z;
		OutV = static_cast<double>(VAxis.X) * Pos.X + static_cast<double>(VAxis.Y) * Pos.Y +
			static_cast<double>(VAxis.Z) * Pos.Z;
	}
};

double Cross2D(double Ax, double Ay, double Bx, double By, double Cx, double Cy)
{
	return (Bx - Ax) * (Cy - Ay) - (By - Ay) * (Cx - Ax);
}

double SignedLoopArea2(const std::vector<FCapPoint2D>& Loop)
{
	double Area2 = 0.0;
	const size_t N = Loop.size();
	for (size_t i = 0; i < N; ++i)
	{
		const auto& A = Loop[i];
		const auto& B = Loop[(i + 1) % N];
		Area2 += A.U * B.V - B.U * A.V;
	}
	return Area2;
}

bool PointInPolygon2D(double U, double V, const std::vector<FCapPoint2D>& Loop)
{
	bool bInside = false;
	const size_t N = Loop.size();
	for (size_t i = 0, j = N - 1; i < N; j = i++)
	{
		const auto& A = Loop[i];
		const auto& B = Loop[j];
		if ((A.V > V) != (B.V > V))
		{
			const double IntersectU = (B.U - A.U) * (V - A.V) / (B.V - A.V) + A.U;
			if (U < IntersectU)
				bInside = !bInside;
		}
	}
	return bInside;
}

bool PointInTriangle2D(double Pu, double Pv, const FCapPoint2D& A, const FCapPoint2D& B, const FCapPoint2D& C)
{
	constexpr double Eps = -1e-12;
	return Cross2D(A.U, A.V, B.U, B.V, Pu, Pv) >= Eps &&
		Cross2D(B.U, B.V, C.U, C.V, Pu, Pv) >= Eps &&
		Cross2D(C.U, C.V, A.U, A.V, Pu, Pv) >= Eps;
}

bool Same2D(const FCapPoint2D& A, const FCapPoint2D& B)
{
	return A.Key == B.Key || (std::abs(A.U - B.U) <= 1e-12 && std::abs(A.V - B.V) <= 1e-12);
}

bool ExtractSimpleLoops2D(const std::vector<std::pair<int32, int32>>& DirectedEdges,
	const std::vector<FCapPoint2D>& Points, std::vector<std::vector<FCapPoint2D>>& OutLoops)
{
	const size_t EdgeCount = DirectedEdges.size();
	std::vector<std::vector<int32>> OutAdj(Points.size());
	for (size_t e = 0; e < EdgeCount; ++e)
		OutAdj[DirectedEdges[e].first].push_back(static_cast<int32>(e));

	std::vector<uint8> Used(EdgeCount, 0);
	for (size_t startEdge = 0; startEdge < EdgeCount; ++startEdge)
	{
		if (Used[startEdge])
			continue;

		std::vector<int32> VertStack;
		std::vector<int32> EdgeStack;
		VertStack.push_back(DirectedEdges[startEdge].first);

		auto PickNextEdge = [&](int32 CurrV, int32 PrevV) -> int32 {
			int32 BestEdge = -1;
			double BestAngle = 1e30;
			const auto& OutList = OutAdj[CurrV];
			for (int32 e : OutList)
			{
				if (Used[e])
					continue;
				if (PrevV < 0)
					return e;
				const int32 NextV = DirectedEdges[e].second;
				const double Bx = Points[PrevV].U - Points[CurrV].U;
				const double By = Points[PrevV].V - Points[CurrV].V;
				const double Ox = Points[NextV].U - Points[CurrV].U;
				const double Oy = Points[NextV].V - Points[CurrV].V;
				const double Ccw = std::atan2(Bx * Oy - By * Ox, Bx * Ox + By * Oy);
				double Cw = -Ccw;
				if (Cw <= 1e-12)
					Cw += 2.0 * 3.14159265358979323846;
				if (NextV == PrevV)
					Cw = 2.0 * 3.14159265358979323846 + 1.0;
				if (Cw < BestAngle)
				{
					BestAngle = Cw;
					BestEdge = e;
				}
			}
			return BestEdge;
		};

		while (true)
		{
			const int32 CurrV = VertStack.back();
			const int32 PrevV = VertStack.size() >= 2 ? VertStack[VertStack.size() - 2] : -1;
			const int32 NextEdge = (EdgeStack.empty() && !Used[startEdge])
				? static_cast<int32>(startEdge)
				: PickNextEdge(CurrV, PrevV);
			if (NextEdge < 0)
				break;

			Used[NextEdge] = 1;
			EdgeStack.push_back(NextEdge);
			const int32 NextV = DirectedEdges[NextEdge].second;

			auto Found = std::find(VertStack.begin(), VertStack.end(), NextV);
			if (Found != VertStack.end())
			{
				const size_t StartIdx = static_cast<size_t>(Found - VertStack.begin());
				std::vector<FCapPoint2D> Loop;
				Loop.reserve(VertStack.size() - StartIdx);
				for (size_t k = StartIdx; k < VertStack.size(); ++k)
					Loop.push_back(Points[VertStack[k]]);
				if (Loop.size() >= 3)
					OutLoops.push_back(std::move(Loop));
				VertStack.resize(StartIdx + 1);
				EdgeStack.resize(StartIdx);
				if (VertStack.size() == 1 && PickNextEdge(VertStack[0], -1) < 0)
					break;
			}
			else
			{
				VertStack.push_back(NextV);
			}
		}
		if (!EdgeStack.empty())
			return false;
	}
	return true;
}

bool BridgeHoleIntoOuter(std::vector<FCapPoint2D>& Outer, const std::vector<FCapPoint2D>& Hole)
{
	if (Outer.size() < 3 || Hole.size() < 3)
		return false;

	size_t MIdx = 0;
	for (size_t i = 1; i < Hole.size(); ++i)
	{
		if (Hole[i].U > Hole[MIdx].U || (Hole[i].U == Hole[MIdx].U && Hole[i].V > Hole[MIdx].V))
			MIdx = i;
	}
	const FCapPoint2D& M = Hole[MIdx];

	bool bFoundRay = false;
	double BestT = 1e30;
	size_t BestA = 0;
	size_t BestB = 0;
	double BestIU = 0.0;
	const size_t ON = Outer.size();
	for (size_t i = 0; i < ON; ++i)
	{
		const size_t j = (i + 1) % ON;
		const FCapPoint2D& A = Outer[i];
		const FCapPoint2D& B = Outer[j];
		if ((A.V <= M.V && B.V >= M.V) || (B.V <= M.V && A.V >= M.V))
		{
			if (std::abs(B.V - A.V) <= 1e-14)
			{
				if (std::abs(A.V - M.V) <= 1e-12)
				{
					const double MinU = std::min(A.U, B.U);
					if (MinU >= M.U - 1e-12 && (MinU - M.U) < BestT)
					{
						bFoundRay = true;
						BestT = std::max(0.0, MinU - M.U);
						BestIU = M.U + BestT;
						BestA = i;
						BestB = j;
					}
				}
				continue;
			}
			const double T = (A.U + (M.V - A.V) * (B.U - A.U) / (B.V - A.V)) - M.U;
			if (T >= -1e-12 && T < BestT)
			{
				bFoundRay = true;
				BestT = std::max(0.0, T);
				BestIU = M.U + BestT;
				BestA = i;
				BestB = j;
			}
		}
	}
	if (!bFoundRay)
		return false;

	size_t PIdx = (Outer[BestA].U >= Outer[BestB].U) ? BestA : BestB;
	if (std::abs(BestIU - Outer[BestA].U) <= 1e-12 && std::abs(M.V - Outer[BestA].V) <= 1e-12)
		PIdx = BestA;
	else if (std::abs(BestIU - Outer[BestB].U) <= 1e-12 && std::abs(M.V - Outer[BestB].V) <= 1e-12)
		PIdx = BestB;

	const FCapPoint2D& P = Outer[PIdx];
	const FCapPoint2D IPoint{M.Key, M.Pos3D, BestIU, M.V};
	const double AreaMIP = Cross2D(M.U, M.V, IPoint.U, IPoint.V, P.U, P.V);

	size_t VisIdx = PIdx;
	if (std::abs(AreaMIP) > 1e-14)
	{
		double BestSlope = 1e30;
		double BestDistSq = 1e30;
		for (size_t i = 0; i < ON; ++i)
		{
			if (i == PIdx)
				continue;
			const FCapPoint2D& R = Outer[i];
			if (Same2D(R, M) || Same2D(R, P))
				continue;
			const bool bInTri = AreaMIP > 0.0
				? PointInTriangle2D(R.U, R.V, M, IPoint, P)
				: PointInTriangle2D(R.U, R.V, M, P, IPoint);
			if (!bInTri)
				continue;
			const double Du = R.U - M.U;
			const double Dv = std::abs(R.V - M.V);
			if (Du <= 1e-14)
				continue;
			const double Slope = Dv / Du;
			const double DistSq = Du * Du + Dv * Dv;
			if (Slope < BestSlope - 1e-12 || (std::abs(Slope - BestSlope) <= 1e-12 && DistSq < BestDistSq))
			{
				BestSlope = Slope;
				BestDistSq = DistSq;
				VisIdx = i;
			}
		}
	}

	std::vector<FCapPoint2D> Merged;
	Merged.reserve(Outer.size() + Hole.size() + 2);
	for (size_t i = 0; i <= VisIdx; ++i)
		Merged.push_back(Outer[i]);
	for (size_t k = 0; k < Hole.size(); ++k)
		Merged.push_back(Hole[(MIdx + k) % Hole.size()]);
	Merged.push_back(Hole[MIdx]);
	Merged.push_back(Outer[VisIdx]);
	for (size_t i = VisIdx + 1; i < Outer.size(); ++i)
		Merged.push_back(Outer[i]);
	Outer = std::move(Merged);
	return true;
}

bool EarClipSimplePolygon(const std::vector<FCapPoint2D>& Poly,
	std::vector<std::array<FCapPoint2D, 3>>& OutTriangles)
{
	if (Poly.size() < 3)
		return false;

	std::vector<size_t> Ring(Poly.size());
	for (size_t i = 0; i < Poly.size(); ++i)
		Ring[i] = i;

	while (Ring.size() > 3)
	{
		bool bClipped = false;
		for (double MinCross : {1e-12, 0.0})
		{
			const size_t N = Ring.size();
			for (size_t i = 0; i < N; ++i)
			{
				const size_t PrevIdx = Ring[(i + N - 1) % N];
				const size_t CurrIdx = Ring[i];
				const size_t NextIdx = Ring[(i + 1) % N];
				const FCapPoint2D& A = Poly[PrevIdx];
				const FCapPoint2D& B = Poly[CurrIdx];
				const FCapPoint2D& C = Poly[NextIdx];
				const double Cross = Cross2D(A.U, A.V, B.U, B.V, C.U, C.V);
				if (!(Cross > MinCross))
					continue;

				bool bContainsPoint = false;
				for (size_t j = 0; j < N; ++j)
				{
					const size_t TestIdx = Ring[j];
					if (TestIdx == PrevIdx || TestIdx == CurrIdx || TestIdx == NextIdx)
						continue;
					const FCapPoint2D& P = Poly[TestIdx];
					if (Same2D(P, A) || Same2D(P, B) || Same2D(P, C))
						continue;
					if (PointInTriangle2D(P.U, P.V, A, B, C))
					{
						bContainsPoint = true;
						break;
					}
				}
				if (bContainsPoint)
					continue;

				if (FVector::Cross(B.Pos3D - A.Pos3D, C.Pos3D - A.Pos3D).SizeSquared() > 0.0f)
					OutTriangles.push_back({A, B, C});
				Ring.erase(Ring.begin() + static_cast<ptrdiff_t>(i));
				bClipped = true;
				break;
			}
			if (bClipped)
				break;
		}
		if (!bClipped)
		{
			bool bDroppedCollinear = false;
			const size_t N = Ring.size();
			for (size_t i = 0; i < N; ++i)
			{
				const FCapPoint2D& A = Poly[Ring[(i + N - 1) % N]];
				const FCapPoint2D& B = Poly[Ring[i]];
				const FCapPoint2D& C = Poly[Ring[(i + 1) % N]];
				if (std::abs(Cross2D(A.U, A.V, B.U, B.V, C.U, C.V)) <= 1e-12)
				{
					Ring.erase(Ring.begin() + static_cast<ptrdiff_t>(i));
					bDroppedCollinear = true;
					break;
				}
			}
			if (!bDroppedCollinear)
				return false;
		}
	}

	if (Ring.size() == 3)
	{
		const FCapPoint2D& A = Poly[Ring[0]];
		const FCapPoint2D& B = Poly[Ring[1]];
		const FCapPoint2D& C = Poly[Ring[2]];
		if (FVector::Cross(B.Pos3D - A.Pos3D, C.Pos3D - A.Pos3D).SizeSquared() > 0.0f)
			OutTriangles.push_back({A, B, C});
	}
	return true;
}

bool BuildCrossSectionCaps(const TArray<FPolygon>& NegPolygons, const FSplitPlane& Plane, float Tolerance,
	int32 CapSection, int32& NextInterface, TArray<FPolygon>& OutNegCaps, TArray<FPolygon>& OutPosCaps)
{
	std::map<FEdge, FEdgeUse> Edges;
	std::map<FPosition, FVector> PosLookup;
	for (const FPolygon& Polygon : NegPolygons)
	{
		const FVertex* Previous = &Polygon.Vertices.Last();
		for (const FVertex& Current : Polygon.Vertices)
		{
			if (Previous->Position != Current.Position &&
				std::abs(SignedDistanceD(Plane, Previous->Position)) <= Tolerance &&
				std::abs(SignedDistanceD(Plane, Current.Position)) <= Tolerance)
			{
				AddEdge(Edges, Previous->Position, Current.Position);
				PosLookup.try_emplace(PositionKey(Previous->Position), Previous->Position);
				PosLookup.try_emplace(PositionKey(Current.Position), Current.Position);
			}
			Previous = &Current;
		}
	}

	const FCapBasis Basis = FCapBasis::FromNormal(Plane.Nx, Plane.Ny, Plane.Nz);
	std::map<FPosition, int32> PointIndices;
	std::vector<FCapPoint2D> Points;
	auto GetPointIdx = [&](const FPosition& Key) -> int32 {
		const auto [It, Inserted] = PointIndices.try_emplace(Key, static_cast<int32>(Points.size()));
		if (Inserted)
		{
			const FVector& Pos3D = PosLookup[Key];
			double U = 0.0, V = 0.0;
			Basis.Project(Pos3D, U, V);
			Points.push_back({Key, Pos3D, U, V});
		}
		return It->second;
	};

	std::vector<std::pair<int32, int32>> DirectedEdges;
	for (const auto& [Edge, Use] : Edges)
	{
		if (Use.Direction == 0)
			continue;
		const int32 IdxA = GetPointIdx(Edge.first);
		const int32 IdxB = GetPointIdx(Edge.second);
		const int32 Repeat = std::abs(Use.Direction);
		for (int32 r = 0; r < Repeat; ++r)
		{
			if (Use.Direction > 0)
				DirectedEdges.emplace_back(IdxB, IdxA);
			else
				DirectedEdges.emplace_back(IdxA, IdxB);
		}
	}

	if (DirectedEdges.empty())
		return true;

	std::vector<std::vector<FCapPoint2D>> Loops;
	if (!ExtractSimpleLoops2D(DirectedEdges, Points, Loops))
		return false;

	struct FLoopInfo
	{
		std::vector<FCapPoint2D> Verts;
		double Area2 = 0.0;
		double MaxU = 0.0;
		std::vector<size_t> Holes;
	};
	std::vector<FLoopInfo> OuterLoops;
	std::vector<FLoopInfo> HoleLoops;
	for (auto& Loop : Loops)
	{
		const double Area2 = SignedLoopArea2(Loop);
		if (std::abs(Area2) <= 1e-10)
			continue;
		double MaxU = Loop[0].U;
		for (const auto& Pt : Loop)
			MaxU = std::max(MaxU, Pt.U);
		if (Area2 > 0.0)
			OuterLoops.push_back({std::move(Loop), Area2, MaxU, {}});
		else
			HoleLoops.push_back({std::move(Loop), Area2, MaxU, {}});
	}

	if (!HoleLoops.empty() && OuterLoops.empty())
		return false;

	for (size_t h = 0; h < HoleLoops.size(); ++h)
	{
		const auto& Hole = HoleLoops[h];
		double TestU = Hole.Verts[0].U;
		double TestV = Hole.Verts[0].V;
		size_t BestOuter = OuterLoops.size();
		double BestArea = 1e30;
		for (size_t o = 0; o < OuterLoops.size(); ++o)
		{
			// Pick a hole vertex not coincident with an outer vertex when pinch-touching.
			for (const auto& HV : Hole.Verts)
			{
				const bool bOnOuter = std::any_of(OuterLoops[o].Verts.begin(), OuterLoops[o].Verts.end(),
					[&](const FCapPoint2D& OV) { return Same2D(HV, OV); });
				if (!bOnOuter)
				{
					TestU = HV.U;
					TestV = HV.V;
					break;
				}
			}
			if (PointInPolygon2D(TestU, TestV, OuterLoops[o].Verts) && OuterLoops[o].Area2 < BestArea)
			{
				BestArea = OuterLoops[o].Area2;
				BestOuter = o;
			}
		}
		if (BestOuter == OuterLoops.size())
			return false;
		OuterLoops[BestOuter].Holes.push_back(h);
	}

	std::vector<std::array<FCapPoint2D, 3>> CapTriangles;
	for (auto& Outer : OuterLoops)
	{
		std::sort(Outer.Holes.begin(), Outer.Holes.end(), [&](size_t A, size_t B) {
			return HoleLoops[A].MaxU > HoleLoops[B].MaxU;
		});
		for (size_t h : Outer.Holes)
		{
			if (!BridgeHoleIntoOuter(Outer.Verts, HoleLoops[h].Verts))
				return false;
		}
		if (!EarClipSimplePolygon(Outer.Verts, CapTriangles))
			return false;
	}

	auto MakeVertex = [](const FCapPoint2D& Pt, const FVector& Normal) {
		FVertex V;
		V.Position = Pt.Pos3D;
		V.Normal = Normal;
		V.UV = FVector2(static_cast<float>(Pt.U * 0.01), static_cast<float>(Pt.V * 0.01));
		return V;
	};

	for (const auto& Tri : CapTriangles)
	{
		const int32 Id = NextInterface++;
		FPolygon NegFace{{MakeVertex(Tri[0], Basis.Normal), MakeVertex(Tri[1], Basis.Normal),
			MakeVertex(Tri[2], Basis.Normal)}, CapSection, Id};
		FPolygon PosFace{{MakeVertex(Tri[2], -Basis.Normal), MakeVertex(Tri[1], -Basis.Normal),
			MakeVertex(Tri[0], -Basis.Normal)}, CapSection, -Id};
		OutNegCaps.Add(std::move(NegFace));
		OutPosCaps.Add(std::move(PosFace));
	}
	return true;
}

void AppendSurfaceCutCaps(const TArray<FPolygon>& RemovedInside, std::span<const FPlane> Planes,
	float Tolerance, TArray<FPolygon>& OutRemaining)
{
	if (RemovedInside.IsEmpty())
		return;

	const float CapTolerance = std::max(Tolerance * 4.0f, 1e-3f);
	int32 NextInterface = 1;
	for (const FPlane& Plane : Planes)
	{
		const FSplitPlane Flipped{
			-static_cast<double>(Plane.Normal.X),
			-static_cast<double>(Plane.Normal.Y),
			-static_cast<double>(Plane.Normal.Z),
			-static_cast<double>(Plane.Distance)
		};
		TArray<FPolygon> UnusedNegCaps;
		TArray<FPolygon> OutwardCaps;
		if (BuildCrossSectionCaps(RemovedInside, Flipped, CapTolerance, 0, NextInterface, UnusedNegCaps, OutwardCaps))
		{
			for (FPolygon& Cap : OutwardCaps)
				OutRemaining.Add(std::move(Cap));
		}
	}
}

bool DecomposeClosedPolyhedron(TArray<FPolygon> Polygons, float PositionTolerance, float SplitTolerance,
	int32 CapSection, int32& NextInterface, TArray<TArray<FPolygon>>& OutCells, int32& SplitBudget, int32 Depth = 0)
{
	if (Polygons.IsEmpty())
		return true;
	if (Depth >= 64 || OutCells.Num() >= 4096 || SplitBudget <= 0)
		return false;

	if (IsConvex(Polygons, PositionTolerance))
	{
		OutCells.Add(std::move(Polygons));
		return true;
	}

	std::vector<FSplitPlane> FacePlanes(Polygons.Num());
	std::vector<uint8> HasPlane(Polygons.Num(), 0);
	std::map<FEdge, std::vector<int32>> EdgeFaces;
	for (int32 i = 0; i < Polygons.Num(); ++i)
	{
		HasPlane[i] = ComputePolygonPlane(Polygons[i], FacePlanes[i].Nx, FacePlanes[i].Ny, FacePlanes[i].Nz,
			FacePlanes[i].D) ? 1 : 0;
		const int32 VCount = Polygons[i].Vertices.Num();
		for (int32 v = 0; v < VCount; ++v)
		{
			const FPosition A = PositionKey(Polygons[i].Vertices[v].Position);
			const FPosition B = PositionKey(Polygons[i].Vertices[(v + 1) % VCount].Position);
			EdgeFaces[A < B ? FEdge(A, B) : FEdge(B, A)].push_back(i);
		}
	}

	std::vector<uint8> IsReflexFace(Polygons.Num(), 0);
	for (const auto& [Edge, Faces] : EdgeFaces)
	{
		if (Faces.size() != 2)
			continue;
		const int32 F0 = Faces[0];
		const int32 F1 = Faces[1];
		if (HasPlane[F0])
		{
			for (const FVertex& V : Polygons[F1].Vertices)
			{
				if (SignedDistanceD(FacePlanes[F0], V.Position) > SplitTolerance)
				{
					IsReflexFace[F0] = 1;
					IsReflexFace[F1] = 1;
					break;
				}
			}
		}
		if (!IsReflexFace[F1] && HasPlane[F1])
		{
			for (const FVertex& V : Polygons[F0].Vertices)
			{
				if (SignedDistanceD(FacePlanes[F1], V.Position) > SplitTolerance)
				{
					IsReflexFace[F0] = 1;
					IsReflexFace[F1] = 1;
					break;
				}
			}
		}
	}

	auto CollectCandidates = [&](bool bReflexOnly) {
		std::vector<FSplitPlane> Unique;
		for (int32 i = 0; i < Polygons.Num(); ++i)
		{
			if (!HasPlane[i] || (bReflexOnly && !IsReflexFace[i]))
				continue;
			const FSplitPlane& Cand = FacePlanes[i];
			const bool bDuplicate = std::any_of(Unique.begin(), Unique.end(), [&](const FSplitPlane& Existing) {
				const double Dot = Existing.Nx * Cand.Nx + Existing.Ny * Cand.Ny + Existing.Nz * Cand.Nz;
				return Dot > 0.99999 && std::abs(Existing.D - Cand.D) <= SplitTolerance;
			});
			if (!bDuplicate)
				Unique.push_back(Cand);
		}
		return Unique;
	};

	std::vector<FSplitPlane> Candidates = CollectCandidates(true);
	if (Candidates.empty())
		Candidates = CollectCandidates(false);

	struct FRankedPlane
	{
		FSplitPlane Plane;
		int32 Score = 0;
	};
	auto RankCandidates = [&](const std::vector<FSplitPlane>& Pool) {
		std::vector<FRankedPlane> Ranked;
		const size_t Step = Pool.size() > 64 ? (Pool.size() / 64) : 1;
		for (size_t c = 0; c < Pool.size(); c += Step)
		{
			const FSplitPlane& P = Pool[c];
			int32 PosCount = 0;
			int32 NegCount = 0;
			int32 SplitCount = 0;
			int32 CoplanarCount = 0;
			bool bHasStrictPos = false;
			bool bHasStrictNeg = false;
			for (const FPolygon& Face : Polygons)
			{
				double MinD = 1e30;
				double MaxD = -1e30;
				for (const FVertex& V : Face.Vertices)
				{
					const double D = SignedDistanceD(P, V.Position);
					MinD = std::min(MinD, D);
					MaxD = std::max(MaxD, D);
				}
				if (MaxD > SplitTolerance)
					bHasStrictPos = true;
				if (MinD < -SplitTolerance)
					bHasStrictNeg = true;
				if (MinD >= -SplitTolerance && MaxD <= SplitTolerance)
					++CoplanarCount;
				else if (MinD >= -SplitTolerance)
					++PosCount;
				else if (MaxD <= SplitTolerance)
					++NegCount;
				else
					++SplitCount;
			}
			if (bHasStrictPos && bHasStrictNeg && (PosCount + SplitCount) > 0 && (NegCount + SplitCount) > 0)
			{
				const int32 Score = 3 * SplitCount + std::abs(PosCount - NegCount) - 2 * CoplanarCount;
				Ranked.push_back({P, Score});
			}
		}
		std::sort(Ranked.begin(), Ranked.end(), [](const FRankedPlane& A, const FRankedPlane& B) {
			return A.Score < B.Score;
		});
		return Ranked;
	};

	std::vector<FRankedPlane> Ranked = RankCandidates(Candidates);
	if (Ranked.empty())
		Ranked = RankCandidates(CollectCandidates(false));

	for (const FRankedPlane& Choice : Ranked)
	{
		const FSplitPlane& Plane = Choice.Plane;
		const FSplitPlane ReversePlane{-Plane.Nx, -Plane.Ny, -Plane.Nz, -Plane.D};
		TArray<FPolygon> PosPolygons;
		TArray<FPolygon> NegPolygons;
		for (int32 i = 0; i < Polygons.Num(); ++i)
		{
			const FPolygon& Face = Polygons[i];
			double MinD = 1e30;
			double MaxD = -1e30;
			for (const FVertex& V : Face.Vertices)
			{
				const double D = SignedDistanceD(Plane, V.Position);
				MinD = std::min(MinD, D);
				MaxD = std::max(MaxD, D);
			}
			if (MinD >= -SplitTolerance && MaxD <= SplitTolerance)
			{
				const double Dot = HasPlane[i]
					? (FacePlanes[i].Nx * Plane.Nx + FacePlanes[i].Ny * Plane.Ny + FacePlanes[i].Nz * Plane.Nz)
					: 1.0;
				if (Dot >= 0.0)
					NegPolygons.Add(Face);
				else
					PosPolygons.Add(Face);
			}
			else if (MinD >= -SplitTolerance)
			{
				PosPolygons.Add(Face);
			}
			else if (MaxD <= SplitTolerance)
			{
				NegPolygons.Add(Face);
			}
			else
			{
				FPolygon PosPiece = ClipPolygonD(Face, Plane, SplitTolerance);
				FPolygon NegPiece = ClipPolygonD(Face, ReversePlane, SplitTolerance);
				if (HasArea(PosPiece.Vertices))
					PosPolygons.Add(std::move(PosPiece));
				if (HasArea(NegPiece.Vertices))
					NegPolygons.Add(std::move(NegPiece));
			}
		}

		if (PosPolygons.IsEmpty() || NegPolygons.IsEmpty())
			continue;

		TArray<FPolygon> NegCaps;
		TArray<FPolygon> PosCaps;
		const int32 SavedNextInterface = NextInterface;
		if (!BuildCrossSectionCaps(NegPolygons, Plane, SplitTolerance, CapSection, NextInterface, NegCaps, PosCaps))
		{
			NextInterface = SavedNextInterface;
			continue;
		}
		for (FPolygon& Cap : NegCaps)
			NegPolygons.Add(std::move(Cap));
		for (FPolygon& Cap : PosCaps)
			PosPolygons.Add(std::move(Cap));

		--SplitBudget;
		return DecomposeClosedPolyhedron(std::move(NegPolygons), PositionTolerance, SplitTolerance, CapSection,
				NextInterface, OutCells, SplitBudget, Depth + 1) &&
			DecomposeClosedPolyhedron(std::move(PosPolygons), PositionTolerance, SplitTolerance, CapSection,
				NextInterface, OutCells, SplitBudget, Depth + 1);
	}
	return false;
}

bool ReconcileCellInterfaces(FMeshCutSolid& Solid, float SplitTolerance)
{
	struct FFaceRef
	{
		int32 CellIdx = 0;
		int32 FaceIdx = 0;
	};
	struct FInterfaceGroup
	{
		std::vector<FFaceRef> Pos;
		std::vector<FFaceRef> Neg;
	};
	std::map<int32, FInterfaceGroup> Groups;
	for (int32 c = 0; c < Solid.Cells.Num(); ++c)
	{
		const TArray<FPolygon>& Cell = Solid.Cells[c];
		for (int32 f = 0; f < Cell.Num(); ++f)
		{
			const int32 Id = Cell[f].Interface;
			if (Id == 0)
				continue;
			if (Id > 0)
				Groups[Id].Pos.push_back({c, f});
			else
				Groups[-Id].Neg.push_back({c, f});
		}
	}

	std::vector<std::vector<uint8>> RemoveFace(Solid.Cells.Num());
	for (int32 c = 0; c < Solid.Cells.Num(); ++c)
		RemoveFace[c].assign(Solid.Cells[c].Num(), 0);
	std::vector<TArray<FPolygon>> AddedFaces(Solid.Cells.Num());
	const int32 CapSection = Solid.MaterialLayout.Sections.Num();

	for (const auto& [GroupId, Group] : Groups)
	{
		if (Group.Pos.empty() || Group.Neg.empty())
			return false;
		if (Group.Pos.size() == 1 && Group.Neg.size() == 1)
		{
			const FPolygon& PF = Solid.Cells[Group.Pos[0].CellIdx][Group.Pos[0].FaceIdx];
			const FPolygon& NF = Solid.Cells[Group.Neg[0].CellIdx][Group.Neg[0].FaceIdx];
			if (PF.Vertices.Num() == NF.Vertices.Num())
			{
				std::vector<FPosition> KP, KN;
				for (const FVertex& V : PF.Vertices)
					KP.push_back(PositionKey(V.Position));
				for (const FVertex& V : NF.Vertices)
					KN.push_back(PositionKey(V.Position));
				std::sort(KP.begin(), KP.end());
				std::sort(KN.begin(), KN.end());
				if (KP == KN)
					continue;
			}
		}

		double Nx = 0.0, Ny = 0.0, Nz = 0.0, D = 0.0;
		const FPolygon& SamplePos = Solid.Cells[Group.Pos[0].CellIdx][Group.Pos[0].FaceIdx];
		if (!ComputePolygonPlane(SamplePos, Nx, Ny, Nz, D))
			return false;
		const FCapBasis Basis = FCapBasis::FromNormal(Nx, Ny, Nz);

		for (const FFaceRef& PR : Group.Pos)
			RemoveFace[PR.CellIdx][PR.FaceIdx] = 1;
		for (const FFaceRef& NR : Group.Neg)
			RemoveFace[NR.CellIdx][NR.FaceIdx] = 1;

		for (const FFaceRef& PR : Group.Pos)
		{
			const FPolygon& PFace = Solid.Cells[PR.CellIdx][PR.FaceIdx];
			for (const FFaceRef& NR : Group.Neg)
			{
				const FPolygon& NFace = Solid.Cells[NR.CellIdx][NR.FaceIdx];
				std::vector<FVector> ExistingVerts;
				ExistingVerts.reserve(PFace.Vertices.Num() + NFace.Vertices.Num());
				for (const FVertex& V : PFace.Vertices)
					ExistingVerts.push_back(V.Position);
				for (const FVertex& V : NFace.Vertices)
					ExistingVerts.push_back(V.Position);

				std::vector<FCapPoint2D> Poly;
				Poly.reserve(PFace.Vertices.Num());
				for (const FVertex& V : PFace.Vertices)
				{
					double U = 0.0, Vc = 0.0;
					Basis.Project(V.Position, U, Vc);
					Poly.push_back({PositionKey(V.Position), V.Position, U, Vc});
				}

				std::vector<FCapPoint2D> ClipPoly;
				ClipPoly.reserve(NFace.Vertices.Num());
				for (int32 idx = NFace.Vertices.Num() - 1; idx >= 0; --idx)
				{
					const FVector& Pos = NFace.Vertices[idx].Position;
					double U = 0.0, Vc = 0.0;
					Basis.Project(Pos, U, Vc);
					ClipPoly.push_back({PositionKey(Pos), Pos, U, Vc});
				}

				for (size_t e = 0; e < ClipPoly.size() && !Poly.empty(); ++e)
				{
					const FCapPoint2D& E0 = ClipPoly[e];
					const FCapPoint2D& E1 = ClipPoly[(e + 1) % ClipPoly.size()];
					const double EdgeLen = std::hypot(E1.U - E0.U, E1.V - E0.V);
					if (EdgeLen <= 1e-14)
						continue;
					const double Tol2D = SplitTolerance * EdgeLen;

					std::vector<FCapPoint2D> Next;
					const auto PushUnique = [&Next](const FCapPoint2D& Pt) {
						if (Next.empty() || Next.back().Key != Pt.Key)
							Next.push_back(Pt);
					};
					const FCapPoint2D* Prev = &Poly.back();
					double PrevSide = Cross2D(E0.U, E0.V, E1.U, E1.V, Prev->U, Prev->V);
					for (const FCapPoint2D& Curr : Poly)
					{
						const double CurrSide = Cross2D(E0.U, E0.V, E1.U, E1.V, Curr.U, Curr.V);
						if ((PrevSide < -Tol2D && CurrSide > Tol2D) || (PrevSide > Tol2D && CurrSide < -Tol2D))
						{
							const double T = PrevSide / (PrevSide - CurrSide);
							FVector InterPos(
								static_cast<float>(Prev->Pos3D.X + (static_cast<double>(Curr.Pos3D.X) - Prev->Pos3D.X) * T),
								static_cast<float>(Prev->Pos3D.Y + (static_cast<double>(Curr.Pos3D.Y) - Prev->Pos3D.Y) * T),
								static_cast<float>(Prev->Pos3D.Z + (static_cast<double>(Curr.Pos3D.Z) - Prev->Pos3D.Z) * T));
							for (const FVector& EV : ExistingVerts)
							{
								if ((InterPos - EV).SizeSquared() <= SplitTolerance * SplitTolerance)
								{
									InterPos = EV;
									break;
								}
							}
							double IU = 0.0, IV = 0.0;
							Basis.Project(InterPos, IU, IV);
							PushUnique({PositionKey(InterPos), InterPos, IU, IV});
						}
						if (CurrSide >= -Tol2D)
							PushUnique(Curr);
						Prev = &Curr;
						PrevSide = CurrSide;
					}
					if (Next.size() > 1 && Next.front().Key == Next.back().Key)
						Next.pop_back();
					Poly = std::move(Next);
				}

				if (Poly.size() < 3 || SignedLoopArea2(Poly) <= static_cast<double>(SplitTolerance) * SplitTolerance)
					continue;

				const int32 NewId = Solid.NextInterface++;
				FPolygon PosOut;
				PosOut.Section = CapSection;
				PosOut.Interface = NewId;
				FPolygon NegOut;
				NegOut.Section = CapSection;
				NegOut.Interface = -NewId;
				for (size_t k = 0; k < Poly.size(); ++k)
				{
					FVertex PV;
					PV.Position = Poly[k].Pos3D;
					PV.Normal = Basis.Normal;
					PV.UV = FVector2(static_cast<float>(Poly[k].U * 0.01), static_cast<float>(Poly[k].V * 0.01));
					PosOut.Vertices.Add(PV);
				}
				for (size_t k = Poly.size(); k > 0; --k)
				{
					const auto& Pt = Poly[k - 1];
					FVertex NV;
					NV.Position = Pt.Pos3D;
					NV.Normal = -Basis.Normal;
					NV.UV = FVector2(static_cast<float>(Pt.U * 0.01), static_cast<float>(Pt.V * 0.01));
					NegOut.Vertices.Add(NV);
				}
				if (HasArea(PosOut.Vertices) && HasArea(NegOut.Vertices))
				{
					AddedFaces[PR.CellIdx].Add(std::move(PosOut));
					AddedFaces[NR.CellIdx].Add(std::move(NegOut));
				}
			}
		}
	}

	for (int32 c = 0; c < Solid.Cells.Num(); ++c)
	{
		TArray<FPolygon> Rebuilt;
		for (int32 f = 0; f < Solid.Cells[c].Num(); ++f)
		{
			if (!RemoveFace[c][f])
				Rebuilt.Add(std::move(Solid.Cells[c][f]));
		}
		for (FPolygon& Added : AddedFaces[c])
			Rebuilt.Add(std::move(Added));
		if (Rebuilt.Num() < 4)
			return false;
		Solid.Cells[c] = std::move(Rebuilt);
	}
	return true;
}

TArray<TArray<FPolygon>> SplitConnectedComponents(TArray<FPolygon>& Polygons, std::vector<double>& OutSignedVolumes)
{
	std::map<FEdge, std::vector<int32>> EdgeToFaces;
	for (int32 i = 0; i < Polygons.Num(); ++i)
	{
		const int32 VCount = Polygons[i].Vertices.Num();
		for (int32 v = 0; v < VCount; ++v)
		{
			const FPosition A = PositionKey(Polygons[i].Vertices[v].Position);
			const FPosition B = PositionKey(Polygons[i].Vertices[(v + 1) % VCount].Position);
			EdgeToFaces[A < B ? FEdge(A, B) : FEdge(B, A)].push_back(i);
		}
	}

	std::vector<uint8> Visited(Polygons.Num(), 0);
	TArray<TArray<FPolygon>> Components;
	OutSignedVolumes.clear();
	for (int32 Start = 0; Start < Polygons.Num(); ++Start)
	{
		if (Visited[Start])
			continue;
		TArray<FPolygon> Comp;
		std::queue<int32> Queue;
		Queue.push(Start);
		Visited[Start] = 1;
		double Vol6 = 0.0;
		const FVector Origin = Polygons[Start].Vertices[0].Position;
		while (!Queue.empty())
		{
			const int32 Curr = Queue.front();
			Queue.pop();
			const FPolygon& Face = Polygons[Curr];
			const FVector& A = Face.Vertices[0].Position;
			const FVector& B = Face.Vertices[1].Position;
			const FVector& C = Face.Vertices[2].Position;
			Vol6 += static_cast<double>(A.X - Origin.X) *
					(static_cast<double>(B.Y - Origin.Y) * (C.Z - Origin.Z) -
					 static_cast<double>(B.Z - Origin.Z) * (C.Y - Origin.Y)) +
				static_cast<double>(A.Y - Origin.Y) *
					(static_cast<double>(B.Z - Origin.Z) * (C.X - Origin.X) -
					 static_cast<double>(B.X - Origin.X) * (C.Z - Origin.Z)) +
				static_cast<double>(A.Z - Origin.Z) *
					(static_cast<double>(B.X - Origin.X) * (C.Y - Origin.Y) -
					 static_cast<double>(B.Y - Origin.Y) * (C.X - Origin.X));
			Comp.Add(std::move(Polygons[Curr]));
			const int32 VCount = Comp.Last().Vertices.Num();
			for (int32 v = 0; v < VCount; ++v)
			{
				const FPosition P0 = PositionKey(Comp.Last().Vertices[v].Position);
				const FPosition P1 = PositionKey(Comp.Last().Vertices[(v + 1) % VCount].Position);
				for (int32 Neighbor : EdgeToFaces[P0 < P1 ? FEdge(P0, P1) : FEdge(P1, P0)])
				{
					if (!Visited[Neighbor])
					{
						Visited[Neighbor] = 1;
						Queue.push(Neighbor);
					}
				}
			}
		}
		Components.Add(std::move(Comp));
		OutSignedVolumes.push_back(Vol6);
	}
	return Components;
}
}

FMeshCutSolidInitResult CreateMeshCutSolidFromClosedMesh(const FStaticMeshData& Source)
{
	FMeshCutSolidInitResult InitResult;
	TArray<FPolygon> Original;
	const bool bReadPolygonsOk = ReadPolygonsWithReason(Source, Original, InitResult.Error, InitResult.ErrorMessage);
	if (!bReadPolygonsOk && (InitResult.Error == EMeshCutSolidInitError::InvalidMeshData ||
		InitResult.Error == EMeshCutSolidInitError::NonFiniteVertex))
	{
		return InitResult;
	}

	if (bReadPolygonsOk)
	{
		const float PositionTolerance = GetPositionTolerance(Original);
		std::vector<double> ComponentVolumes;
		TArray<TArray<FPolygon>> Components = SplitConnectedComponents(Original, ComponentVolumes);
		if (Components.Num() == 1 && IsConvex(Components[0], PositionTolerance))
		{
			auto Solid = std::make_shared<FMeshCutSolid>();
			Solid->PositionTolerance = PositionTolerance;
			Solid->MaterialLayout.Sections = Source.Sections;
			Solid->MaterialLayout.MaterialSlots = Source.MaterialSlots;
			Solid->Cells.Add(std::move(Components[0]));
			InitResult.Solid = std::move(Solid);
			InitResult.Error = EMeshCutSolidInitError::None;
			InitResult.ErrorMessage.clear();
			InitResult.bUsedSingleConvexCell = true;
			return InitResult;
		}
		// Restore Original polygons by re-moving from Components if needed, or just reuse Components below.
		Original.Empty();
		for (TArray<FPolygon>& Comp : Components)
			for (FPolygon& Poly : Comp)
				Original.Add(std::move(Poly));
	}

	const FMeshCutCDTResult CDTResult = DecomposeClosedMeshWithCDT(Source);
	if (CDTResult.IsValid())
	{
		auto Solid = std::make_shared<FMeshCutSolid>();
		Solid->PositionTolerance = CDTResult.PositionTolerance;
		Solid->NextInterface = CDTResult.NextInterface;
		Solid->MaterialLayout.Sections = Source.Sections;
		Solid->MaterialLayout.MaterialSlots = Source.MaterialSlots;
		Solid->Cells.Reserve(CDTResult.Cells.Num());
		for (const TArray<FMeshCutCDTFace>& CDTCell : CDTResult.Cells)
		{
			TArray<FPolygon>& OutCell = Solid->Cells.Emplace_GetRef();
			OutCell.Reserve(CDTCell.Num());
			for (const FMeshCutCDTFace& Face : CDTCell)
			{
				FPolygon Poly;
				Poly.Vertices = Face.Vertices;
				Poly.Section = Face.Section;
				Poly.Interface = Face.Interface;
				OutCell.Add(std::move(Poly));
			}
		}

		const float SplitTolerance = std::max(Solid->PositionTolerance * 4.0f, 1e-7f);
		const float CellConformTol = std::max(SplitTolerance, 1e-7f);
		bool bValid = !Solid->Cells.IsEmpty() && ReconcileCellInterfaces(*Solid, SplitTolerance);
		if (bValid)
		{
			for (int32 c = 0; c < Solid->Cells.Num(); ++c)
			{
				if (!ConformBoundary(Solid->Cells[c], CellConformTol, true))
				{
					bValid = false;
					break;
				}
			}
		}
		if (bValid)
		{
			InitResult.Solid = std::move(Solid);
			InitResult.Error = EMeshCutSolidInitError::None;
			InitResult.ErrorMessage.clear();
			InitResult.bUsedSingleConvexCell = (InitResult.Solid->Cells.Num() == 1);
			return InitResult;
		}
	}
	else if (CDTResult.Error != EMeshCutSolidInitError::DecompositionFailed)
	{
		if (bReadPolygonsOk || InitResult.Error == EMeshCutSolidInitError::None)
		{
			InitResult.Error = CDTResult.Error;
			InitResult.ErrorMessage = CDTResult.ErrorMessage;
		}
		return InitResult;
	}

	if (!bReadPolygonsOk)
	{
		InitResult.Error = CDTResult.Error != EMeshCutSolidInitError::None
			? CDTResult.Error
			: EMeshCutSolidInitError::DecompositionFailed;
		if (!CDTResult.ErrorMessage.empty())
			InitResult.ErrorMessage = CDTResult.ErrorMessage;
		return InitResult;
	}

	const float PositionTolerance = GetPositionTolerance(Original);
	const float SplitTolerance = std::max(PositionTolerance * 4.0f, 1e-7f);
	auto Solid = std::make_shared<FMeshCutSolid>();
	Solid->PositionTolerance = PositionTolerance;
	Solid->MaterialLayout.Sections = Source.Sections;
	Solid->MaterialLayout.MaterialSlots = Source.MaterialSlots;

	std::vector<double> ComponentVolumes;
	TArray<TArray<FPolygon>> Components = SplitConnectedComponents(Original, ComponentVolumes);
	const int32 CapSection = Source.Sections.Num();

	int32 SplitBudget = 1024;
	const bool bAllPositive = std::all_of(ComponentVolumes.begin(), ComponentVolumes.end(), [](double V) {
		return V > 0.0;
	});
	if (bAllPositive && Components.Num() > 1)
	{
		for (TArray<FPolygon>& Comp : Components)
		{
			if (!DecomposeClosedPolyhedron(std::move(Comp), PositionTolerance, SplitTolerance, CapSection,
					Solid->NextInterface, Solid->Cells, SplitBudget))
			{
				InitResult.Error = EMeshCutSolidInitError::DecompositionFailed;
				InitResult.ErrorMessage = "Failed to decompose closed concave mesh component into convex cells.";
				return InitResult;
			}
		}
	}
	else
	{
		TArray<FPolygon> Combined;
		for (TArray<FPolygon>& Comp : Components)
			for (FPolygon& Poly : Comp)
				Combined.Add(std::move(Poly));
		if (!DecomposeClosedPolyhedron(std::move(Combined), PositionTolerance, SplitTolerance, CapSection,
				Solid->NextInterface, Solid->Cells, SplitBudget))
		{
			InitResult.Error = EMeshCutSolidInitError::DecompositionFailed;
			InitResult.ErrorMessage = "Failed to decompose closed concave mesh into convex cells.";
			return InitResult;
		}
	}

	if (Solid->Cells.IsEmpty() || !ReconcileCellInterfaces(*Solid, SplitTolerance))
	{
		InitResult.Error = EMeshCutSolidInitError::DecompositionFailed;
		InitResult.ErrorMessage = "Failed to reconcile internal cell interfaces after decomposition.";
		return InitResult;
	}

	const float CellConformTol = std::max(SplitTolerance, 1e-7f);
	for (int32 c = 0; c < Solid->Cells.Num(); ++c)
	{
		TArray<FPolygon>& Cell = Solid->Cells[c];
		if (!ConformBoundary(Cell, CellConformTol, true))
		{
			InitResult.Error = EMeshCutSolidInitError::DecompositionFailed;
			InitResult.ErrorMessage = "Decomposed convex cell " + std::to_string(c) + " failed closed-manifold boundary check.";
			return InitResult;
		}
	}

	InitResult.Solid = std::move(Solid);
	InitResult.Error = EMeshCutSolidInitError::None;
	InitResult.ErrorMessage.clear();
	InitResult.bUsedSingleConvexCell = false;
	return InitResult;
}

std::shared_ptr<const FMeshCutSolid> CreateMeshCutSolidFromClosedConvexMesh(const FStaticMeshData& Source)
{
	auto Solid = std::make_shared<FMeshCutSolid>();
	TArray<FPolygon>& Original = Solid->Cells.Emplace_GetRef();
	if (!ReadPolygons(Source, Original))
		return nullptr;
	Solid->PositionTolerance = GetPositionTolerance(Original);
	if (!IsConvex(Original, Solid->PositionTolerance))
		return nullptr;
	Solid->MaterialLayout.Sections = Source.Sections;
	Solid->MaterialLayout.MaterialSlots = Source.MaterialSlots;
	return Solid;
}

namespace
{
bool IsFiniteVec2(const FVector2& V)
{
	return std::isfinite(V.X) && std::isfinite(V.Y);
}

bool IsFiniteVec3(const FVector& V)
{
	return std::isfinite(V.X) && std::isfinite(V.Y) && std::isfinite(V.Z);
}

bool IsFiniteVec4(const FVector4& V)
{
	return std::isfinite(V.X) && std::isfinite(V.Y) && std::isfinite(V.Z) && std::isfinite(V.W);
}

bool IsFiniteVertex(const FVertex& V)
{
	return IsFiniteVec3(V.Position) && IsFiniteVec3(V.Normal) && IsFiniteVec4(V.Tangent) &&
		IsFiniteVec2(V.UV) && IsFiniteVec4(V.Color);
}

void SerializeCutVertex(FStructuredArchive::FSlot Slot, FVertex& Vertex)
{
	FStructuredArchive::FRecord Record = Slot.EnterRecord();
	Record << SA_VALUE("Position", Vertex.Position);
	Record << SA_VALUE("Normal", Vertex.Normal);
	Record << SA_VALUE("Tangent", Vertex.Tangent);
	Record << SA_VALUE("UV", Vertex.UV);
	Record << SA_VALUE("Color", Vertex.Color);
}
}

bool SerializeMeshCutSolid(FStructuredArchive::FSlot Slot, std::shared_ptr<const FMeshCutSolid>& Solid)
{
	FArchive& Ar = Slot.GetUnderlyingArchive();
	if (Ar.IsSaving() && !Solid)
		return false;

	FMeshCutSolid Working;
	if (Ar.IsSaving())
		Working = *Solid;

	FStructuredArchive::FRecord Root = Slot.EnterRecord();
	Root << SA_VALUE("PositionTolerance", Working.PositionTolerance);
	Root << SA_VALUE("NextInterface", Working.NextInterface);

	{
		FStructuredArchive::FRecord LayoutRec = Root.EnterRecord("MaterialLayout");
		int32 SectionCount = Working.MaterialLayout.Sections.Num();
		FStructuredArchive::FArray SectionsArr = LayoutRec.EnterArray("Sections", SectionCount);
		if (Ar.IsLoading())
		{
			if (SectionCount < 0)
				return false;
			Working.MaterialLayout.Sections.SetNum(SectionCount);
		}
		for (int32 i = 0; i < SectionCount; ++i)
		{
			FStaticMeshSection& Sec = Working.MaterialLayout.Sections[i];
			FStructuredArchive::FRecord SecRec = SectionsArr.EnterElement().EnterRecord();
			SecRec << SA_VALUE("StartIndex", Sec.StartIndex);
			SecRec << SA_VALUE("IndexCount", Sec.IndexCount);
			SecRec << SA_VALUE("MaterialSlotIndex", Sec.MaterialSlotIndex);
		}

		int32 SlotCount = Working.MaterialLayout.MaterialSlots.Num();
		FStructuredArchive::FArray SlotsArr = LayoutRec.EnterArray("MaterialSlots", SlotCount);
		if (Ar.IsLoading())
		{
			if (SlotCount < 0)
				return false;
			Working.MaterialLayout.MaterialSlots.SetNum(SlotCount);
		}
		for (int32 i = 0; i < SlotCount; ++i)
		{
			FStaticMaterialSlot& MatSlot = Working.MaterialLayout.MaterialSlots[i];
			FStructuredArchive::FRecord MatRec = SlotsArr.EnterElement().EnterRecord();
			MatRec << SA_VALUE("Name", MatSlot.Name);
			MatRec << SA_VALUE("BaseColor", MatSlot.BaseColor);
			MatRec << SA_VALUE("DiffuseTexturePath", MatSlot.DiffuseTexturePath);
			MatRec << SA_VALUE("NormalTexturePath", MatSlot.NormalTexturePath);
		}
	}

	{
		int32 CellCount = Working.Cells.Num();
		FStructuredArchive::FArray CellsArr = Root.EnterArray("Cells", CellCount);
		if (Ar.IsLoading())
		{
			if (CellCount <= 0)
				return false;
			Working.Cells.SetNum(CellCount);
		}
		for (int32 CellIdx = 0; CellIdx < CellCount; ++CellIdx)
		{
			TArray<FPolygon>& Cell = Working.Cells[CellIdx];
			int32 FaceCount = Cell.Num();
			FStructuredArchive::FArray FacesArr = CellsArr.EnterElement().EnterArray(FaceCount);
			if (Ar.IsLoading())
			{
				if (FaceCount < 4)
					return false;
				Cell.SetNum(FaceCount);
			}
			for (int32 FaceIdx = 0; FaceIdx < FaceCount; ++FaceIdx)
			{
				FPolygon& Face = Cell[FaceIdx];
				FStructuredArchive::FRecord FaceRec = FacesArr.EnterElement().EnterRecord();
				FaceRec << SA_VALUE("Section", Face.Section);
				FaceRec << SA_VALUE("Interface", Face.Interface);
				int32 VertCount = Face.Vertices.Num();
				FStructuredArchive::FArray VertsArr = FaceRec.EnterArray("Vertices", VertCount);
				if (Ar.IsLoading())
				{
					if (VertCount < 3)
						return false;
					Face.Vertices.SetNum(VertCount);
				}
				for (int32 VertIdx = 0; VertIdx < VertCount; ++VertIdx)
					SerializeCutVertex(VertsArr.EnterElement(), Face.Vertices[VertIdx]);
			}
		}
	}

	if (Ar.IsLoading())
	{
		if (Ar.IsError() || !std::isfinite(Working.PositionTolerance) || Working.PositionTolerance < 0.0f ||
			Working.NextInterface < 1 || Working.MaterialLayout.Sections.IsEmpty() ||
			Working.MaterialLayout.MaterialSlots.IsEmpty())
		{
			return false;
		}
		for (const FStaticMeshSection& Sec : Working.MaterialLayout.Sections)
		{
			if (Sec.IndexCount % 3 != 0 ||
				Sec.MaterialSlotIndex >= static_cast<uint32>(Working.MaterialLayout.MaterialSlots.Num()))
			{
				return false;
			}
		}
		for (const FStaticMaterialSlot& MatSlot : Working.MaterialLayout.MaterialSlots)
		{
			if (!IsFiniteVec4(MatSlot.BaseColor))
				return false;
		}
		const int32 MaxSection = Working.MaterialLayout.Sections.Num();
		for (const TArray<FPolygon>& Cell : Working.Cells)
		{
			if (Cell.Num() < 4)
				return false;
			for (const FPolygon& Face : Cell)
			{
				if (Face.Vertices.Num() < 3 || Face.Section < 0 || Face.Section > MaxSection)
					return false;
				for (const FVertex& V : Face.Vertices)
				{
					if (!IsFiniteVertex(V))
						return false;
				}
			}
		}
		Solid = std::make_shared<FMeshCutSolid>(std::move(Working));
	}
	return true;
}

namespace
{
constexpr uint32 BakedCutSolidMagic = 0x444C534Bu; // "KSLD"
constexpr uint32 BakedCutSolidFormatVersion = 1;
constexpr uint32 BakedCutSolidDecompositionVersion = 1;

struct FBakedCutSolidHeader
{
	uint32 Magic = BakedCutSolidMagic;
	uint32 FormatVersion = BakedCutSolidFormatVersion;
	uint32 DecompositionVersion = BakedCutSolidDecompositionVersion;
	uint32 Reserved = 0;
	uint64 GeometryHash = 0;
	float PositionTolerance = 0.0f;
	int32 NextInterface = 1;
	int32 CellCount = 0;
	int32 Reserved2 = 0;
};

void HashBytes(uint64& State, const void* Data, size_t Size)
{
	const auto* Bytes = static_cast<const uint8*>(Data);
	for (size_t i = 0; i < Size; ++i)
	{
		State ^= Bytes[i];
		State *= 1099511628211ull;
	}
}

template <typename T>
void HashValue(uint64& State, const T& Value)
{
	HashBytes(State, &Value, sizeof(T));
}
} // namespace

uint64 ComputeMeshCutGeometryHash(const FStaticMeshData& Source)
{
	uint64 Hash = 14695981039346656037ull;
	const uint32 VertCount = static_cast<uint32>(Source.Vertices.Num());
	const uint32 IndexCount = static_cast<uint32>(Source.Indices.Num());
	const uint32 SectionCount = static_cast<uint32>(Source.Sections.Num());
	const uint32 SlotCount = static_cast<uint32>(Source.MaterialSlots.Num());
	HashValue(Hash, VertCount);
	HashValue(Hash, IndexCount);
	HashValue(Hash, SectionCount);
	HashValue(Hash, SlotCount);

	for (const FVertex& V : Source.Vertices)
	{
		HashValue(Hash, V.Position);
		HashValue(Hash, V.Normal);
		HashValue(Hash, V.Tangent);
		HashValue(Hash, V.UV);
		HashValue(Hash, V.Color);
	}
	if (!Source.Indices.IsEmpty())
		HashBytes(Hash, Source.Indices.GetData(), Source.Indices.Num() * sizeof(uint32));
	for (const FStaticMeshSection& Sec : Source.Sections)
	{
		HashValue(Hash, Sec.StartIndex);
		HashValue(Hash, Sec.IndexCount);
		HashValue(Hash, Sec.MaterialSlotIndex);
	}
	return Hash;
}

bool SaveBakedMeshCutSolid(const std::filesystem::path& FilePath, const FMeshCutSolid& Solid, uint64 GeometryHash)
{
	if (FilePath.empty() || Solid.Cells.IsEmpty())
		return false;

	std::error_code EC;
	if (FilePath.has_parent_path())
		std::filesystem::create_directories(FilePath.parent_path(), EC);

	std::ofstream Out(FilePath, std::ios::binary | std::ios::trunc);
	if (!Out.is_open())
		return false;

	FBakedCutSolidHeader Header;
	Header.GeometryHash = GeometryHash;
	Header.PositionTolerance = Solid.PositionTolerance;
	Header.NextInterface = Solid.NextInterface;
	Header.CellCount = Solid.Cells.Num();
	Out.write(reinterpret_cast<const char*>(&Header), sizeof(Header));

	for (const TArray<FPolygon>& Cell : Solid.Cells)
	{
		const int32 FaceCount = Cell.Num();
		Out.write(reinterpret_cast<const char*>(&FaceCount), sizeof(FaceCount));
		for (const FPolygon& Face : Cell)
		{
			const int32 VertCount = Face.Vertices.Num();
			Out.write(reinterpret_cast<const char*>(&Face.Section), sizeof(Face.Section));
			Out.write(reinterpret_cast<const char*>(&Face.Interface), sizeof(Face.Interface));
			Out.write(reinterpret_cast<const char*>(&VertCount), sizeof(VertCount));
			if (VertCount > 0)
				Out.write(reinterpret_cast<const char*>(Face.Vertices.GetData()),
					static_cast<std::streamsize>(VertCount) * sizeof(FVertex));
		}
	}

	Out.flush();
	return !Out.fail();
}

bool LoadBakedMeshCutSolid(const std::filesystem::path& FilePath, uint64 ExpectedGeometryHash,
	const FStaticMeshData& Source, std::shared_ptr<const FMeshCutSolid>& OutSolid)
{
	OutSolid.reset();
	if (FilePath.empty() || Source.Sections.IsEmpty() || Source.MaterialSlots.IsEmpty())
		return false;

	std::ifstream In(FilePath, std::ios::binary);
	if (!In.is_open())
		return false;

	FBakedCutSolidHeader Header;
	In.read(reinterpret_cast<char*>(&Header), sizeof(Header));
	if (In.fail() || Header.Magic != BakedCutSolidMagic ||
		Header.FormatVersion != BakedCutSolidFormatVersion ||
		Header.DecompositionVersion != BakedCutSolidDecompositionVersion ||
		Header.GeometryHash != ExpectedGeometryHash ||
		!std::isfinite(Header.PositionTolerance) || Header.PositionTolerance < 0.0f ||
		Header.NextInterface < 1 || Header.CellCount <= 0)
	{
		return false;
	}

	auto Loaded = std::make_shared<FMeshCutSolid>();
	Loaded->PositionTolerance = Header.PositionTolerance;
	Loaded->NextInterface = Header.NextInterface;
	Loaded->MaterialLayout.Sections = Source.Sections;
	Loaded->MaterialLayout.MaterialSlots = Source.MaterialSlots;
	Loaded->Cells.SetNum(Header.CellCount);

	const int32 MaxSection = Source.Sections.Num();
	for (int32 CellIdx = 0; CellIdx < Header.CellCount; ++CellIdx)
	{
		int32 FaceCount = 0;
		In.read(reinterpret_cast<char*>(&FaceCount), sizeof(FaceCount));
		if (In.fail() || FaceCount < 4)
			return false;

		TArray<FPolygon>& Cell = Loaded->Cells[CellIdx];
		Cell.SetNum(FaceCount);
		for (int32 FaceIdx = 0; FaceIdx < FaceCount; ++FaceIdx)
		{
			FPolygon& Face = Cell[FaceIdx];
			int32 VertCount = 0;
			In.read(reinterpret_cast<char*>(&Face.Section), sizeof(Face.Section));
			In.read(reinterpret_cast<char*>(&Face.Interface), sizeof(Face.Interface));
			In.read(reinterpret_cast<char*>(&VertCount), sizeof(VertCount));
			if (In.fail() || VertCount < 3 || Face.Section < 0 || Face.Section > MaxSection)
				return false;

			Face.Vertices.SetNum(VertCount);
			In.read(reinterpret_cast<char*>(Face.Vertices.GetData()),
				static_cast<std::streamsize>(VertCount) * sizeof(FVertex));
			if (In.fail())
				return false;

			for (const FVertex& V : Face.Vertices)
			{
				if (!IsFiniteVertex(V))
					return false;
			}
		}
	}

	OutSolid = std::move(Loaded);
	return true;
}

bool PeekBakedMeshCutSolidHeader(const std::filesystem::path& FilePath, uint64 ExpectedGeometryHash,
	int32& OutCellCount, bool& OutIsStale)
{
	OutCellCount = 0;
	OutIsStale = false;
	if (FilePath.empty())
		return false;

	std::ifstream In(FilePath, std::ios::binary);
	if (!In.is_open())
		return false;

	FBakedCutSolidHeader Header;
	In.read(reinterpret_cast<char*>(&Header), sizeof(Header));
	if (In.fail() || Header.Magic != BakedCutSolidMagic)
		return false;

	OutCellCount = Header.CellCount;
	OutIsStale = Header.FormatVersion != BakedCutSolidFormatVersion ||
		Header.DecompositionVersion != BakedCutSolidDecompositionVersion ||
		Header.GeometryHash != ExpectedGeometryHash ||
		Header.CellCount <= 0;
	return true;
}
