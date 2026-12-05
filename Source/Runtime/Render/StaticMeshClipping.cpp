#include "EnginePCH.h"
#include "Render/StaticMeshClipping.h"
#include "Serialization/MathSerialization.h"

#include <cmath>
#include <limits>
#include <map>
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

bool ReadPolygons(const FStaticMeshData& Source, TArray<FPolygon>& Polygons)
{
	FString Error;
	if (!Source.Validate(Error))
		return false;

	std::map<FEdge, FEdgeUse> Edges;
	const FVector Origin = Source.Vertices[Source.Indices[0]].Position;
	double SignedVolumeTimesSix = 0.0;
	uint32 NextIndex = 0;
	for (int32 SectionIndex = 0; SectionIndex < Source.Sections.Num(); ++SectionIndex)
	{
		const FStaticMeshSection& Section = Source.Sections[SectionIndex];
		if (Section.StartIndex != NextIndex || Section.IndexCount % 3 != 0 ||
			Section.IndexCount > static_cast<uint32>(Source.Indices.Num()) - NextIndex)
			return false;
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
					return false;
			}
			if (FVector::Cross(B.Position - A.Position, C.Position - A.Position).SizeSquared() == 0.0f)
				return false;
			SignedVolumeTimesSix += FVector::Dot(A.Position - Origin, FVector::Cross(B.Position - Origin, C.Position - Origin));
			AddEdge(Edges, A.Position, B.Position);
			AddEdge(Edges, B.Position, C.Position);
			AddEdge(Edges, C.Position, A.Position);
			Polygons.Add({{A, B, C}, SectionIndex});
		}
	}
	return SignedVolumeTimesSix > 0.0 && std::all_of(Edges.begin(), Edges.end(), [](const auto& Item) {
		return Item.second.Count == 2 && Item.second.Direction == 0;
	});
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

bool IsConvex(const TArray<FPolygon>& Polygons, float Tolerance)
{
	for (const FPolygon& Face : Polygons)
	{
		const FVector& Origin = Face.Vertices[0].Position;
		const FVector Normal = FVector::Cross(Face.Vertices[1].Position - Origin,
			Face.Vertices[2].Position - Origin).GetSafeNormal(0.0f);
		for (const FPolygon& Polygon : Polygons)
			for (const FVertex& Corner : Polygon.Vertices)
				if (FVector::Dot(Normal, Corner.Position - Origin) > Tolerance)
					return false;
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
	std::map<FPosition, FVector> Positions;
	for (const FPolygon& Polygon : Polygons)
		for (const FVertex& Corner : Polygon.Vertices)
			Positions.try_emplace(PositionKey(Corner.Position), Corner.Position);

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
			std::map<float, FVector> Interior;
			for (const auto& Entry : Positions)
			{
				const FVector& Point = Entry.second;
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

EMeshSubtractResult SubtractVolumeFromMeshSurface(const FStaticMeshData& Source, std::span<const FPlane> Planes,
	float Tolerance, FStaticMeshData& OutMesh)
{
	OutMesh = {};
	FString Error;
	if (!IsValidCutVolume(Planes, Tolerance) || !Source.Validate(Error))
		return EMeshSubtractResult::Failed;

	TArray<FPolygon> Remaining;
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
	int32 UnusedCutSlot = INDEX_NONE;
	return WritePolygons(Source, Remaining, OutMesh, UnusedCutSlot, false)
		? EMeshSubtractResult::Subtracted : EMeshSubtractResult::Failed;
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

EMeshSubtractResult SubtractVolumeFromMeshCutSolid(const FStaticMeshData& Source, const FMeshCutSolid* Current,
	std::span<const FPlane> Planes, float Tolerance, std::shared_ptr<const FMeshCutSolid>& OutSolid,
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot, FMeshCutIntersection* OutIntersection)
{
	OutMesh = {};
	OutCutMaterialSlot = INDEX_NONE;
	if (!IsValidCutVolume(Planes, Tolerance))
		return EMeshSubtractResult::Failed;

	auto Remaining = std::make_shared<FMeshCutSolid>();
	if (Current)
	{
		if (!MeshCutSolidIntersectsVolume(*Current, Planes, Tolerance))
			return EMeshSubtractResult::Unchanged;
		*Remaining = *Current;
	}
	else
	{
		TArray<FPolygon>& Original = Remaining->Cells.Emplace_GetRef();
		if (!ReadPolygons(Source, Original))
			return EMeshSubtractResult::UnsupportedMesh;
		Remaining->PositionTolerance = GetPositionTolerance(Original);
		if (!IsConvex(Original, Remaining->PositionTolerance))
			return EMeshSubtractResult::UnsupportedMesh;
		Remaining->MaterialLayout.Sections = Source.Sections;
		Remaining->MaterialLayout.MaterialSlots = Source.MaterialSlots;
		if (!MeshCutSolidIntersectsVolume(*Remaining, Planes, Tolerance))
			return EMeshSubtractResult::Unchanged;
	}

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
	OutMesh = std::move(Result);
	OutCutMaterialSlot = CutSlot;
	OutSolid = std::move(Remaining);
	if (OutIntersection)
		*OutIntersection = std::move(Captured);
	return bRemoved ? EMeshSubtractResult::Removed : EMeshSubtractResult::Subtracted;
}

bool BuildMeshFromMeshCutSolid(const FMeshCutSolid& Solid, FStaticMeshData& OutMesh, int32& OutCutMaterialSlot)
{
	OutMesh = {};
	OutCutMaterialSlot = INDEX_NONE;
	return BuildMeshCutBoundary(Solid, OutMesh, OutCutMaterialSlot);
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
