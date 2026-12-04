#include "EnginePCH.h"
#include "Render/StaticMeshClipping.h"

#include <limits>
#include <map>
#include <tuple>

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
	FPolygon Result{{}, Polygon.Section};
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

ESolidClip ClipSolid(TArray<FPolygon>& Polygons, std::span<const FPlane> Planes, float Tolerance,
	int32 CapSection, TArray<FPolygon>* Exterior = nullptr)
{
	bool bCut = false;
	for (const FPlane& Plane : Planes)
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
		if (!bOutside)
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
	FStaticMeshData& OutMesh, int32& OutCutMaterialSlot)
{
	OutMesh.MaterialSlots = Source.MaterialSlots;
	const int32 CapSection = Source.Sections.Num();
	const int32 CutSlot = OutMesh.MaterialSlots.Add({"CutSurface"});
	for (int32 Section = 0; Section <= CapSection; ++Section)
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

// Later splits can add vertices along earlier outside edges. Insert those positions on
// both sides before triangulation, then verify the resulting directed boundary edges.
bool ConformBoundary(TArray<FPolygon>& Polygons, float Tolerance)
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
	return std::all_of(Edges.begin(), Edges.end(), [](const auto& Item) {
		return Item.second.Count == 2 && Item.second.Direction == 0;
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
	if (!std::isfinite(Tolerance) || Tolerance <= 0.0f || Planes.empty())
		return EMeshSubtractResult::Failed;
	for (const FPlane& Plane : Planes)
		if (!std::isfinite(Plane.Distance) || !std::isfinite(Plane.Normal.SizeSquared()) ||
			Plane.Normal.SizeSquared() <= 0.0f)
			return EMeshSubtractResult::Failed;

	TArray<FPolygon> Intersection;
	if (!ReadPolygons(Source, Intersection))
		return EMeshSubtractResult::UnsupportedMesh;
	float Extent = 0.0f;
	const FVector Origin = Intersection[0].Vertices[0].Position;
	for (const FPolygon& Polygon : Intersection)
		for (const FVertex& Corner : Polygon.Vertices)
			Extent = std::max(Extent, (Corner.Position - Origin).Size());
	const float PositionTolerance = Extent * std::numeric_limits<float>::epsilon() * 4.0f;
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
