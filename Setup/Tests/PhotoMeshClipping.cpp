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
	bPassed &= Check(TestClosedConvexMeshVolume(*Cube, InteriorBox, 0.001f) == EMeshClipResult::Captured,
		"A placement volume entirely inside a protected cube must count as penetration");
	const FPlane TangentWall{{1, 0, 0}, -50};
	bPassed &= Check(TestClosedConvexMeshVolume(*Cube, {&TangentWall, 1}, 0.001f) == EMeshClipResult::Empty,
		"Placement volume touching only the face of a protected cube must not count as penetration");
	bPassed &= Check(ClipClosedConvexMesh(*Cube, InteriorBox, 0.001f, Output, CutSlot) == EMeshClipResult::Captured &&
		IsClosed(Output) && Output.AABB.Min == FVector(-10, -12, -15) && Output.AABB.Max == FVector(10, 12, 15),
		"Six planes wholly inside a cube must produce the closed volume");
	const FPlane NearCornerPlanes[] = {{{0.21081136f, -0.89449036f, -0.21222231f}, 44.795559f},
		{{-0.36724463f, -0.53989589f, -0.75818181f}, 83.264931f}};
	bPassed &= Check(ClipClosedConvexMesh(*Cube, NearCornerPlanes, 0.001f, Output, CutSlot) == EMeshClipResult::Captured &&
		IsClosed(Output), "Adjacent cuts near a cube corner must preserve short edges without zero-area triangles");

	const auto CheckDifference = [&](std::span<const FPlane> Planes, double ExpectedVolume, const char* Message) {
		const auto Result = SubtractVolumeFromClosedConvexMesh(*Cube, Planes, 0.001f, Output, CutSlot);
		const bool bSubtracted = Result == EMeshSubtractResult::Subtracted && CutSlot == 2;
		double VolumeTimesSix = 0;
		bool bCutFacesPointIntoVolume = true;
		for (const FStaticMeshSection& Section : Output.Sections)
			for (uint32 Index = Section.StartIndex; Index < Section.StartIndex + Section.IndexCount; Index += 3)
			{
				const FVertex& A = Output.Vertices[Output.Indices[Index]];
				const FVertex& B = Output.Vertices[Output.Indices[Index + 1]];
				const FVertex& C = Output.Vertices[Output.Indices[Index + 2]];
				VolumeTimesSix += FVector::Dot(A.Position, FVector::Cross(B.Position, C.Position));
				if (Section.MaterialSlotIndex == 2)
					bCutFacesPointIntoVolume &= std::any_of(Planes.begin(), Planes.end(), [&](const FPlane& Plane) {
						return FVector::Dot(Plane.Normal, A.Normal) > 0.99f &&
							FVector::Dot(Plane.Normal, FVector::Cross(B.Position - A.Position, C.Position - A.Position)) > 0.0f;
					});
			}
		return Check(bSubtracted && IsClosed(Output) && bCutFacesPointIntoVolume &&
			std::abs(VolumeTimesSix / 6.0 - ExpectedVolume) < 0.5, Message);
	};
	bPassed &= CheckDifference(InteriorBox, 1000000 - 20 * 24 * 30, "An interior box must leave a closed, inward-facing cavity");
	const FPlane Tunnel[] = {{{1, 0, 0}, 60}, {{-1, 0, 0}, 60}, {{0, 1, 0}, 23}, {{0, -1, 0}, 17},
		{{0, 0, 1}, 16}, {{0, 0, -1}, 13}};
	bPassed &= CheckDifference(Tunnel, 1000000 - 100 * 40 * 29, "A through cut must leave a closed wall with a tunnel");
	const FPlane Pocket[] = {{{1, 0, 0}, 0}, {{-1, 0, 0}, 50}, {{0, 1, 0}, 23}, {{0, -1, 0}, 17},
		{{0, 0, 1}, 16}, {{0, 0, -1}, 13}};
	bPassed &= CheckDifference(Pocket, 1000000 - 50 * 40 * 29, "A cut ending on a source face must leave an open pocket");
	const float Diagonal = std::sqrt(0.5f);
	const FPlane RotatedTunnel[] = {{{0, Diagonal, Diagonal}, 21}, {{0, -Diagonal, -Diagonal}, 19},
		{{0, -Diagonal, Diagonal}, 18}, {{0, Diagonal, -Diagonal}, 15}};
	bPassed &= CheckDifference(RotatedTunnel, 1000000 - 100 * 40 * 33,
		"An oblique tunnel must stitch the cap and wall subdivisions");
	const FPlane Slab[] = {{{1, 0, 0}, 10}, {{-1, 0, 0}, 10}};
	bPassed &= CheckDifference(Slab, 800000, "A through slab must keep both disconnected pieces in one closed mesh");
	FStaticMeshData PlacedPiece;
	bPassed &= Check(ClipClosedConvexMesh(*Cube, {&MidPlane, 1}, 0.001f, PlacedPiece, CutSlot) ==
		EMeshClipResult::Captured, "The first photo must produce a capped piece to place");
	const FPlane RecapturePlane{{0, 1, 0}, 0};
	bPassed &= Check(ClipClosedConvexMesh(PlacedPiece, {&RecapturePlane, 1}, 0.001f, Output, CutSlot) ==
		EMeshClipResult::Captured && IsClosed(Output) && Output.AABB.Min == FVector(0, 0, -50) &&
		Output.AABB.Max == FVector(50, 50, 50), "Recapture must keep only the inside of the placed piece");
	bPassed &= Check(SubtractVolumeFromClosedConvexMesh(PlacedPiece, {&RecapturePlane, 1}, 0.001f, Output, CutSlot) ==
		EMeshSubtractResult::Subtracted && IsClosed(Output) && Output.AABB.Min == FVector(0, -50, -50) &&
		Output.AABB.Max == FVector(50, 0, 50), "Recapture must leave the closed outside of the placed piece");
	bPassed &= Check(SubtractVolumeFromClosedConvexMesh(PlacedPiece, {&SupportingPlane, 1}, 0.001f, Output, CutSlot) ==
		EMeshSubtractResult::Removed && Output.Indices.IsEmpty(), "Full recapture must remove the placed piece");
	for (const FPlane& Plane : {FPlane{{1, 0, 0}, -60}, FPlane{{1, 0, 0}, -50},
		FPlane{{1, 1, 0}, -100}, FPlane{{1, 1, 1}, -150}})
		bPassed &= Check(SubtractVolumeFromClosedConvexMesh(*Cube, {&Plane, 1}, 0.001f, Output, CutSlot) ==
			EMeshSubtractResult::Unchanged && Output.Indices.IsEmpty(), "Outside or touching volumes must preserve the source");
	const FPlane LateSeparation[] = {MidPlane, {{0, 1, 0}, -60}};
	bPassed &= Check(SubtractVolumeFromClosedConvexMesh(*Cube, LateSeparation, 0.001f, Output, CutSlot) ==
		EMeshSubtractResult::Unchanged && Output.Indices.IsEmpty(), "A late separating plane must discard intermediate cuts");
	bPassed &= Check(SubtractVolumeFromClosedConvexMesh(*Cube, {&SupportingPlane, 1}, 0.001f, Output, CutSlot) ==
		EMeshSubtractResult::Removed && Output.Indices.IsEmpty(), "Full containment must report removal");
	bPassed &= Check(SubtractVolumeFromClosedConvexMesh(*Cube, {}, 0.001f, Output, CutSlot) ==
		EMeshSubtractResult::Failed, "Invalid volume parameters must report failure");
	Cube->Sections.Last().IndexCount -= 3;
	Cube->Indices.Pop();
	Cube->Indices.Pop();
	Cube->Indices.Pop();
	bPassed &= Check(SubtractVolumeFromClosedConvexMesh(*Cube, InteriorBox, 0.001f, Output, CutSlot) ==
		EMeshSubtractResult::UnsupportedMesh, "An open source must report unsupported geometry");
	return bPassed ? 0 : 1;
}
