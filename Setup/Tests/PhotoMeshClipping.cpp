#include "EnginePCH.h"
#include "Render/GeometryGenerator.h"
#include "Render/StaticMeshClipping.h"

#include <algorithm>
#include <iostream>
#include <map>
#include <tuple>

namespace
{
using FPosition = std::tuple<float, float, float>;
using FEdge = std::pair<FPosition, FPosition>;

FPosition PositionKey(const FVector& P)
{
	return {P.X, P.Y, P.Z};
}

bool IsClosed(const FStaticMeshData& Mesh)
{
	std::map<FEdge, std::pair<int, int>> Edges;
	for (int32 Index = 0; Index < Mesh.Indices.Num(); Index += 3)
	{
		const FVector& A = Mesh.Vertices[Mesh.Indices[Index]].Position;
		const FVector& B = Mesh.Vertices[Mesh.Indices[Index + 1]].Position;
		const FVector& C = Mesh.Vertices[Mesh.Indices[Index + 2]].Position;
		if (FVector::Cross(B - A, C - A).SizeSquared() == 0.0f)
			return false;
		const FPosition Keys[] = {PositionKey(A), PositionKey(B), PositionKey(C)};
		for (int Edge = 0; Edge < 3; ++Edge)
		{
			const auto& From = Keys[Edge];
			const auto& To = Keys[(Edge + 1) % 3];
			const bool bForward = From < To;
			auto& [Count, Direction] = Edges[std::minmax(From, To)];
			++Count;
			Direction += bForward ? 1 : -1;
		}
	}
	return !Edges.empty() && std::all_of(Edges.begin(), Edges.end(), [](const auto& Item) {
		return Item.second == std::pair{2, 0};
	});
}
}

int main()
{
	auto Cube = FGeometryGenerator::CreateCube(100.0f, FVector4(1, 1, 1, 1));
	Cube->MaterialSlots.Add({"First"});
	Cube->MaterialSlots.Add({"Second"});
	Cube->Sections.Add({0, 18, 0});
	Cube->Sections.Add({18, 18, 1});
	FStaticMeshData Output;
	int32 CutSlot = INDEX_NONE;
	const auto Check = [](bool bPassed, const char* Message) {
		if (!bPassed)
			std::cerr << Message << '\n';
		return bPassed;
	};
	bool bPassed = true;
	for (const FPlane& Plane : {FPlane{{1, 0, 0}, -50}, FPlane{{1, 1, 0}, -100}, FPlane{{1, 1, 1}, -150}})
		bPassed &= Check(ClipClosedConvexMesh(*Cube, {&Plane, 1}, 0.001f, Output, CutSlot) == EMeshClipResult::Empty,
			"A tangent face, edge, or vertex must not produce a piece");
	const FPlane SupportingPlane{{1, 0, 0}, 50};
	bPassed &= Check(ClipClosedConvexMesh(*Cube, {&SupportingPlane, 1}, 0.001f, Output, CutSlot) == EMeshClipResult::Captured &&
		CutSlot == INDEX_NONE && Output.Indices.Num() == 36 && IsClosed(Output), "A supporting plane must preserve the whole cube");
	const FPlane DiagonalPlane{{1, 1, 0}, 0};
	bPassed &= Check(ClipClosedConvexMesh(*Cube, {&DiagonalPlane, 1}, 0.001f, Output, CutSlot) == EMeshClipResult::Captured &&
		CutSlot == 2 && IsClosed(Output), "A diagonal cut through existing edges must close with a distinct cap slot");
	const FPlane MidPlane{{1, 0, 0}, 0};
	bPassed &= Check(ClipClosedConvexMesh(*Cube, {&MidPlane, 1}, 0.001f, Output, CutSlot) == EMeshClipResult::Captured &&
		IsClosed(Output) && Output.Sections.Num() == 3 && Output.MaterialSlots[0].Name == "First" &&
		Output.MaterialSlots[1].Name == "Second", "Cutting must preserve both original material slots");
	bool bInterpolatedUV = false;
	bool bCapWinding = CutSlot == 2;
	for (const FStaticMeshSection& Section : Output.Sections)
	{
		for (uint32 Index = Section.StartIndex; Index < Section.StartIndex + Section.IndexCount; Index += 3)
		{
			const FVertex& A = Output.Vertices[Output.Indices[Index]];
			const FVertex& B = Output.Vertices[Output.Indices[Index + 1]];
			const FVertex& C = Output.Vertices[Output.Indices[Index + 2]];
			if (Section.MaterialSlotIndex == static_cast<uint32>(CutSlot))
				bCapWinding &= FVector::Cross(B.Position - A.Position, C.Position - A.Position).X < 0.0f && A.Normal.X == -1.0f;
			else
				for (const FVertex* Vertex : {&A, &B, &C})
					bInterpolatedUV |= Vertex->Position == FVector(0, -50, -50) && Vertex->UV == FVector2(0.5f, 1.0f);
		}
	}
	bPassed &= Check(bInterpolatedUV && bCapWinding, "The side UV must interpolate and the cap must face outward");
	const FPlane CornerPlane{{1, 1, 1}, -50};
	bPassed &= Check(ClipClosedConvexMesh(*Cube, {&CornerPlane, 1}, 0.001f, Output, CutSlot) == EMeshClipResult::Captured &&
		IsClosed(Output), "A positive-volume cut through existing vertices must remain closed");
	const FPlane InteriorBox[] = {{{1, 0, 0}, 10}, {{-1, 0, 0}, 10}, {{0, 1, 0}, 12}, {{0, -1, 0}, 12},
		{{0, 0, 1}, 15}, {{0, 0, -1}, 15}};
	bPassed &= Check(ClipClosedConvexMesh(*Cube, InteriorBox, 0.001f, Output, CutSlot) == EMeshClipResult::Captured &&
		IsClosed(Output) && Output.AABB.Min == FVector(-10, -12, -15) && Output.AABB.Max == FVector(10, 12, 15),
		"Six planes wholly inside a cube must produce the closed volume");
	const FPlane NearCornerPlanes[] = {{{0.21081136f, -0.89449036f, -0.21222231f}, 44.795559f},
		{{-0.36724463f, -0.53989589f, -0.75818181f}, 83.264931f}};
	bPassed &= Check(ClipClosedConvexMesh(*Cube, NearCornerPlanes, 0.001f, Output, CutSlot) == EMeshClipResult::Captured &&
		IsClosed(Output), "Adjacent cuts near a cube corner must preserve short edges without zero-area triangles");
	return bPassed ? 0 : 1;
}
