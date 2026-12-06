#include "EnginePCH.h"
#include "Asset/FbxImporter/FbxMeshBake.h"
#include "Render/GeometryGenerator.h"
#include "Render/StaticMeshClipping.h"
#include "ConcaveMeshFixtures.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <tuple>

using namespace ConcaveMeshFixtures;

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
	const auto CheckBoundary = [&](double ExpectedVolume, const char* Message, bool bAllowSharedEdges = false) {
		double VolumeTimesSix = 0.0;
		for (int32 Index = 0; Index < Output.Indices.Num(); Index += 3)
		{
			const FVector& A = Output.Vertices[Output.Indices[Index]].Position;
			const FVector& B = Output.Vertices[Output.Indices[Index + 1]].Position;
			const FVector& C = Output.Vertices[Output.Indices[Index + 2]].Position;
			VolumeTimesSix += FVector::Dot(A, FVector::Cross(B, C));
		}
		return Check(IsClosed(Output, bAllowSharedEdges) &&
			std::abs(VolumeTimesSix / 6.0 - ExpectedVolume) < 0.5, Message);
	};
	std::shared_ptr<const FMeshCutSolid> FirstSolid;
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, nullptr, Tunnel, 0.001f, FirstSolid, Output, CutSlot) ==
		EMeshSubtractResult::Subtracted, "A first tunnel must retain a solid for subsequent cuts");
	bPassed &= CheckBoundary(1000000 - 100 * 40 * 29, "The first tunnel must expose only the solid boundary");
	if (!FirstSolid)
		return 1;
	const FPlane DisjointTunnel[] = {{{1, 0, 0}, 60}, {{-1, 0, 0}, 60}, {{0, 1, 0}, -26},
		{{0, -1, 0}, 36}, {{0, 0, 1}, 10}, {{0, 0, -1}, 10}};
	const FPlane OverlappingTunnel[] = {{{1, 0, 0}, 60}, {{-1, 0, 0}, 60}, {{0, 1, 0}, -7},
		{{0, -1, 0}, 32}, {{0, 0, 1}, 10}, {{0, 0, -1}, 10}};
	const FPlane TouchingTunnel[] = {{{1, 0, 0}, 60}, {{-1, 0, 0}, 60}, {{0, 1, 0}, -17},
		{{0, -1, 0}, 32}, {{0, 0, 1}, 10}, {{0, 0, -1}, 10}};
	std::shared_ptr<const FMeshCutSolid> SecondSolid;
	const auto CheckSecondCut = [&](std::span<const FPlane> Cut, double AdditionalVolume, const char* Message) {
		if (!Check(SubtractVolumeFromMeshCutSolid(*Cube, FirstSolid.get(), Cut, 0.001f, SecondSolid, Output, CutSlot) ==
			EMeshSubtractResult::Subtracted && CutSlot == 2, Message))
			return false;
		return CheckBoundary(1000000 - 100 * 40 * 29 - AdditionalVolume, Message);
	};
	bPassed &= CheckSecondCut(DisjointTunnel, 100 * 10 * 20, "A disjoint cut must preserve both tunnels");
	bPassed &= CheckSecondCut(TouchingTunnel, 100 * 15 * 20, "An adjacent cut must expose formerly shared cell faces");
	bPassed &= CheckSecondCut(OverlappingTunnel, 100 * 15 * 20, "An overlapping cut must preserve the old opening");
	const FPlane EdgeAdjacentTunnel[] = {{{1, 0, 0}, 60}, {{-1, 0, 0}, 60}, {{0, 1, 0}, -17},
		{{0, -1, 0}, 32}, {{0, 0, 1}, -13}, {{0, 0, -1}, 23}};
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, FirstSolid.get(), EdgeAdjacentTunnel, 0.001f,
		SecondSolid, Output, CutSlot) == EMeshSubtractResult::Subtracted &&
		CheckBoundary(1000000 - 100 * 40 * 29 - 100 * 15 * 10, "Edge-adjacent openings must remain closed", true),
		"A second opening that shares only an edge must still remove solid material");
	const FPlane InsideOpening[] = {{{1, 0, 0}, 10}, {{-1, 0, 0}, 10}, {{0, 1, 0}, 12},
		{{0, -1, 0}, 17}, {{0, 0, 1}, 8}, {{0, 0, -1}, 8}};
	bPassed &= Check(!MeshCutSolidIntersectsVolume(*FirstSolid, Tunnel, 0.001f) &&
		!MeshCutSolidIntersectsVolume(*FirstSolid, InsideOpening, 0.001f),
		"Empty or tangent-only volumes must not intersect the remaining solid");
	const auto SavedSolid = SecondSolid;
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, FirstSolid.get(), Tunnel, 0.001f,
		SecondSolid, Output, CutSlot) == EMeshSubtractResult::Unchanged && SecondSolid == SavedSolid,
		"A repeated empty cut must leave the previous solid untouched");
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, FirstSolid.get(), {&SupportingPlane, 1}, 0.001f,
		SecondSolid, Output, CutSlot) == EMeshSubtractResult::Removed && Output.Indices.IsEmpty() &&
		!MeshCutSolidIntersectsVolume(*SecondSolid, Tunnel, 0.001f), "Full removal must leave an empty solid");
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, nullptr, RotatedTunnel, 0.001f, FirstSolid, Output, CutSlot) ==
		EMeshSubtractResult::Subtracted, "An oblique first cut must retain a solid");
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, FirstSolid.get(), OverlappingTunnel, 0.001f, SecondSolid,
		Output, CutSlot) == EMeshSubtractResult::Subtracted && IsClosed(Output) &&
		!MeshCutSolidIntersectsVolume(*SecondSolid, RotatedTunnel, 0.001f),
		"An overlapping cut at a different angle must preserve the oblique opening and a closed exterior");
	const FPlane CrossingSlab[] = {{{0, 1, 0}, 10}, {{0, -1, 0}, 10}};
	FMeshCutIntersection Capture;
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, nullptr, Slab, 0.001f, FirstSolid, Output, CutSlot) ==
		EMeshSubtractResult::Subtracted &&
		SubtractVolumeFromMeshCutSolid(*Cube, FirstSolid.get(), CrossingSlab, 0.001f, SecondSolid, Output, CutSlot) ==
		EMeshSubtractResult::Subtracted && CheckBoundary(640000, "Two crossing slabs must keep four closed blocks"),
		"Repeated cuts must support multiple disconnected remnants");
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, FirstSolid.get(), CrossingSlab, 0.001f,
		SecondSolid, Output, CutSlot, &Capture) == EMeshSubtractResult::Subtracted &&
		CheckBoundary(640000, "The world must keep the volume outside the recapture slab"),
		"Recapture must split the current solid");
	Output = std::move(Capture.Mesh);
	bPassed &= CheckBoundary(160000, "The photo must contain both blocks without filling the old gap");
	if (!Capture.Solid)
		return 1;
	const auto Hulls = GetMeshCutSolidConvexHulls(*Capture.Solid);
	bPassed &= Check(Hulls.Num() == 2 && std::all_of(Hulls.begin(), Hulls.end(), [](const auto& Hull) {
		return Hull.Num() >= 4 && (std::all_of(Hull.begin(), Hull.end(), [](const FVector& P) { return P.X <= -10; }) ||
			std::all_of(Hull.begin(), Hull.end(), [](const FVector& P) { return P.X >= 10; }));
	}), "Convex collision hulls must leave the space between captured blocks open");
	bPassed &= Check(!MeshCutSolidIntersectsVolume(*Capture.Solid, Slab, 0.001f) &&
		MeshCutSolidIntersectsVolume(*Capture.Solid, CrossingSlab, 0.001f),
		"The captured solid must retain the old opening after placement");
	const auto PreviousCapture = Capture.Solid;
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, FirstSolid.get(), Slab, 0.001f, SecondSolid,
		Output, CutSlot, &Capture) == EMeshSubtractResult::Unchanged && Capture.Solid == PreviousCapture,
		"Capturing only the existing opening must produce no new piece");
	bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Cube, PreviousCapture.get(), {&SupportingPlane, 1}, 0.001f,
		SecondSolid, Output, CutSlot, &Capture) == EMeshSubtractResult::Removed && Output.Indices.IsEmpty(),
		"Fully recapturing the placed blocks must remove their world geometry");
	Output = std::move(Capture.Mesh);
	bPassed &= CheckBoundary(160000, "Fully recaptured blocks must keep their original volume");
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
	FGeometryGenerator::CreateDefaultMeshDatas();
	const FStaticMeshData* Cabinet = FGeometryGenerator::GetMeshData("PortalCabinet");
	if (!Check(Cabinet != nullptr, "The portal fixture must use the generated cabinet"))
		return 1;
	FStaticMeshData CabinetRemainder;
	const FPlane CutCabinet{{0, 1, 0}, 0};
	bPassed &= Check(SubtractVolumeFromMeshSurface(*Cabinet, {&CutCabinet, 1}, 0.001f, CabinetRemainder) ==
		EMeshSubtractResult::Subtracted && CabinetRemainder.MaterialSlots.Num() == Cabinet->MaterialSlots.Num() &&
		std::all_of(CabinetRemainder.Vertices.begin(), CabinetRemainder.Vertices.end(),
			[](const FVertex& Vertex) { return Vertex.Position.Y <= 0.001f; }),
		"A partial portal cut must remove the intersecting surface and keep the opposite side");
	const FPlane MissCabinet[] = {CutCabinet, {{0, 0, 1}, -2000}};
	bPassed &= Check(SubtractVolumeFromMeshSurface(*Cabinet, MissCabinet, 0.001f, Output) ==
		EMeshSubtractResult::Unchanged && Output.Indices.IsEmpty(),
		"A separating plane must preserve the whole portal surface");
	FStaticMeshData GrazingTriangle;
	GrazingTriangle.Vertices.SetNum(3);
	GrazingTriangle.Vertices[0].Position = FVector(1, -100, 0);
	GrazingTriangle.Vertices[1].Position = FVector(-1, 1, 0);
	GrazingTriangle.Vertices[2].Position = FVector(0.0005f, 0.01f, 0);
	GrazingTriangle.Indices = {0, 1, 2};
	GrazingTriangle.MaterialSlots.Add({"Cabinet"});
	GrazingTriangle.Sections.Add({0, 3, 0});
	const FPlane GrazingVolumes[][2] = {{{{1, 0, 0}, 0}, {{0, 1, 0}, 0}},
		{{{0, 1, 0}, 0}, {{1, 0, 0}, 0}}};
	for (const auto& Volume : GrazingVolumes)
		bPassed &= Check(SubtractVolumeFromMeshSurface(GrazingTriangle, Volume, 0.001f, Output) ==
			EMeshSubtractResult::Unchanged, "A sub-tolerance surface intersection must not depend on plane order");

	const FPlane ContainCabinet{{1, 0, 0}, 2000};
	bPassed &= Check(SubtractVolumeFromMeshSurface(CabinetRemainder, {&ContainCabinet, 1}, 0.001f, Output) ==
		EMeshSubtractResult::Removed && Output.Indices.IsEmpty(),
		"Full removal must also work on a previously cut portal surface");

	Cube->Sections.Last().IndexCount -= 3;
	Cube->Indices.Pop();
	Cube->Indices.Pop();
	Cube->Indices.Pop();
	bPassed &= Check(SubtractVolumeFromClosedConvexMesh(*Cube, InteriorBox, 0.001f, Output, CutSlot) ==
		EMeshSubtractResult::UnsupportedMesh, "An open source must report unsupported geometry");

	// Slice 1: CreateMeshCutSolidFromClosedMesh initialization errors & convex fast path
	{
		auto ClosedCube = FGeometryGenerator::CreateCube(100.0f, FVector4(1, 1, 1, 1));
		ClosedCube->MaterialSlots.Add({"First"});
		ClosedCube->Sections.Add({0, 36, 0});
		const FMeshCutSolidInitResult ConvexInit = CreateMeshCutSolidFromClosedMesh(*ClosedCube);
		bPassed &= Check(ConvexInit.IsValid() && ConvexInit.Error == EMeshCutSolidInitError::None &&
			ConvexInit.bUsedSingleConvexCell && GetMeshCutSolidCellCount(*ConvexInit.Solid) == 1,
			"Convex closed mesh must use single-cell fast path");

		const FMeshCutSolidInitResult OpenInit = CreateMeshCutSolidFromClosedMesh(*Cube);
		bPassed &= Check(!OpenInit.IsValid() && OpenInit.Error == EMeshCutSolidInitError::OpenOrNonManifold &&
			!OpenInit.ErrorMessage.empty(), "Open mesh must report OpenOrNonManifold with reason");

		FStaticMeshData InvertedCube = *ClosedCube;
		for (int32 i = 0; i < InvertedCube.Indices.Num(); i += 3)
			std::swap(InvertedCube.Indices[i + 1], InvertedCube.Indices[i + 2]);
		const FMeshCutSolidInitResult InvertedInit = CreateMeshCutSolidFromClosedMesh(InvertedCube);
		bPassed &= Check(!InvertedInit.IsValid() && InvertedInit.Error == EMeshCutSolidInitError::NonPositiveVolume &&
			!InvertedInit.ErrorMessage.empty(), "Inverted mesh must report NonPositiveVolume with reason");

		FStaticMeshData DegenerateMesh = *ClosedCube;
		DegenerateMesh.Vertices[DegenerateMesh.Indices[1]].Position = DegenerateMesh.Vertices[DegenerateMesh.Indices[0]].Position;
		const FMeshCutSolidInitResult DegenerateInit = CreateMeshCutSolidFromClosedMesh(DegenerateMesh);
		bPassed &= Check(!DegenerateInit.IsValid() && DegenerateInit.Error == EMeshCutSolidInitError::DegenerateTriangle &&
			!DegenerateInit.ErrorMessage.empty(), "Degenerate triangle must report DegenerateTriangle with reason");

		FStaticMeshData NonFiniteMesh = *ClosedCube;
		NonFiniteMesh.Vertices[0].Position.X = std::numeric_limits<float>::quiet_NaN();
		const FMeshCutSolidInitResult NonFiniteInit = CreateMeshCutSolidFromClosedMesh(NonFiniteMesh);
		bPassed &= Check(!NonFiniteInit.IsValid() && NonFiniteInit.Error == EMeshCutSolidInitError::NonFiniteVertex &&
			!NonFiniteInit.ErrorMessage.empty(), "Non-finite vertex must report NonFiniteVertex with reason");

		FStaticMeshData EmptyMesh;
		const FMeshCutSolidInitResult EmptyInit = CreateMeshCutSolidFromClosedMesh(EmptyMesh);
		bPassed &= Check(!EmptyInit.IsValid() && EmptyInit.Error == EMeshCutSolidInitError::InvalidMeshData &&
			!EmptyInit.ErrorMessage.empty(), "Empty mesh must report InvalidMeshData with reason");
	}

	// Slice 2: L-wall, through-pipe, and disconnected chunks decomposition + cutting
	{
		const FStaticMeshData LWall = MakeLWallMesh();
		const FMeshCutSolidInitResult LInit = CreateMeshCutSolidFromClosedMesh(LWall);
		bPassed &= Check(LInit.IsValid() && !LInit.bUsedSingleConvexCell && GetMeshCutSolidCellCount(*LInit.Solid) >= 2,
			"L-shaped wall must decompose into multiple convex cells");
		if (LInit.IsValid())
		{
			FStaticMeshData Rebuilt;
			int32 RebuiltCutSlot = INDEX_NONE;
			bPassed &= Check(BuildMeshFromMeshCutSolid(*LInit.Solid, Rebuilt, RebuiltCutSlot) &&
				RebuiltCutSlot == INDEX_NONE && IsClosed(Rebuilt) &&
				std::abs(ComputeMeshVolume(Rebuilt) - 3000000.0) < 1.0 &&
				Rebuilt.MaterialSlots.Num() >= 2 && Rebuilt.MaterialSlots[0].Name == "WallA" &&
				Rebuilt.MaterialSlots[1].Name == "WallB",
				"Rebuilt L-wall must stay closed, preserve volume/materials, and expose no internal faces");

			const FPlane NotchEmpty[] = {{{1, 0, 0}, -110}, {{-1, 0, 0}, 190}, {{0, 1, 0}, -110},
				{{0, -1, 0}, 190}, {{0, 0, 1}, -10}, {{0, 0, -1}, 90}};
			std::shared_ptr<const FMeshCutSolid> RemSolid;
			FStaticMeshData RemMesh;
			int32 RemCutSlot = INDEX_NONE;
			bPassed &= Check(!MeshCutSolidIntersectsVolume(*LInit.Solid, NotchEmpty, 0.001f) &&
				SubtractVolumeFromMeshCutSolid(*LInit.Solid, NotchEmpty, 0.001f, RemSolid, RemMesh, RemCutSlot) ==
				EMeshSubtractResult::Unchanged,
				"Cutting empty space in the L-wall notch must be unchanged");

			const FPlane TouchingBoundary{{1, 0, 0}, -200};
			bPassed &= Check(!MeshCutSolidIntersectsVolume(*LInit.Solid, {&TouchingBoundary, 1}, 0.001f) &&
				SubtractVolumeFromMeshCutSolid(*LInit.Solid, {&TouchingBoundary, 1}, 0.001f, RemSolid, RemMesh, RemCutSlot) ==
				EMeshSubtractResult::Unchanged,
				"Boundary-touching volume on L-wall must be unchanged");

			const FPlane CrossCut[] = {{{1, 0, 0}, -50}, {{-1, 0, 0}, 150}, {{0, 1, 0}, -20},
				{{0, -1, 0}, 150}, {{0, 0, 1}, 10}, {{0, 0, -1}, 110}};
			FMeshCutIntersection Capture;
			bPassed &= Check(SubtractVolumeFromMeshCutSolid(*LInit.Solid, CrossCut, 0.001f, RemSolid, RemMesh,
				RemCutSlot, &Capture) == EMeshSubtractResult::Subtracted &&
				IsClosed(RemMesh) && IsClosed(Capture.Mesh) &&
				std::abs(ComputeMeshVolume(RemMesh) - 1950000.0) < 1.0 &&
				std::abs(ComputeMeshVolume(Capture.Mesh) - 1050000.0) < 1.0 &&
				RemMesh.MaterialSlots[0].Name == "WallA" && RemMesh.MaterialSlots[1].Name == "WallB" &&
				Capture.Mesh.MaterialSlots[0].Name == "WallA" && Capture.Mesh.MaterialSlots[1].Name == "WallB",
				"L-wall cut must produce closed intersection and remainder with exact volume sum and materials");

			bool bHasExactUV = false;
			for (const FVertex& V : Capture.Mesh.Vertices)
				if ((V.Position - FVector(50, 20, 0)).SizeSquared() < 0.01f &&
					std::abs(V.UV.X - 0.75f) < 0.001f && std::abs(V.UV.Y - 0.70f) < 0.001f)
					bHasExactUV = true;
			bPassed &= Check(bHasExactUV, "L-wall cut must interpolate and preserve original surface UVs");
		}

		const FStaticMeshData Pipe = MakeThroughPipeMesh();
		const FMeshCutSolidInitResult PipeInit = CreateMeshCutSolidFromClosedMesh(Pipe);
		bPassed &= Check(PipeInit.IsValid() && !PipeInit.bUsedSingleConvexCell &&
			GetMeshCutSolidCellCount(*PipeInit.Solid) >= 2,
			"Through-pipe must decompose into convex cells");
		if (PipeInit.IsValid())
		{
			FStaticMeshData RebuiltPipe;
			int32 PipeCutSlot = INDEX_NONE;
			bPassed &= Check(BuildMeshFromMeshCutSolid(*PipeInit.Solid, RebuiltPipe, PipeCutSlot) &&
				PipeCutSlot == INDEX_NONE && IsClosed(RebuiltPipe) &&
				std::abs(ComputeMeshVolume(RebuiltPipe) - 6000000.0) < 1.0,
				"Rebuilt pipe must keep through-hole, closed boundary, and exact volume");

			const FPlane InsideHole[] = {{{1, 0, 0}, 40}, {{-1, 0, 0}, 40}, {{0, 1, 0}, 40},
				{{0, -1, 0}, 40}, {{0, 0, 1}, 10}, {{0, 0, -1}, 210}};
			std::shared_ptr<const FMeshCutSolid> RemPipe;
			FStaticMeshData RemPipeMesh;
			int32 RemPipeSlot = INDEX_NONE;
			bPassed &= Check(!MeshCutSolidIntersectsVolume(*PipeInit.Solid, InsideHole, 0.001f) &&
				SubtractVolumeFromMeshCutSolid(*PipeInit.Solid, InsideHole, 0.001f, RemPipe, RemPipeMesh, RemPipeSlot) ==
				EMeshSubtractResult::Unchanged,
				"Volume passing only through pipe hole must be unchanged");

			const FPlane PipeSlice[] = {{{1, 0, 0}, 120}, {{-1, 0, 0}, 120}, {{0, 1, 0}, 30},
				{{0, -1, 0}, 30}, {{0, 0, 1}, -60}, {{0, 0, -1}, 140}};
			FMeshCutIntersection PipeCap;
			bPassed &= Check(SubtractVolumeFromMeshCutSolid(*PipeInit.Solid, PipeSlice, 0.001f, RemPipe, RemPipeMesh,
				RemPipeSlot, &PipeCap) == EMeshSubtractResult::Subtracted &&
				IsClosed(RemPipeMesh) && IsClosed(PipeCap.Mesh) &&
				std::abs(ComputeMeshVolume(RemPipeMesh) - 5520000.0) < 1.0 &&
				std::abs(ComputeMeshVolume(PipeCap.Mesh) - 480000.0) < 1.0 &&
				!MeshCutSolidIntersectsVolume(*RemPipe, InsideHole, 0.001f),
				"Transverse pipe cut must preserve through-hole and volume sum");

			const FPlane SecondPipeCut[] = {{{1, 0, 0}, -60}, {{-1, 0, 0}, 90}, {{0, 1, 0}, 80},
				{{0, -1, 0}, 80}, {{0, 0, 1}, -100}, {{0, 0, -1}, 180}};
			std::shared_ptr<const FMeshCutSolid> RemPipe2;
			FStaticMeshData RemPipeMesh2;
			bPassed &= Check(SubtractVolumeFromMeshCutSolid(*RemPipe, SecondPipeCut, 0.001f, RemPipe2, RemPipeMesh2,
				RemPipeSlot) == EMeshSubtractResult::Subtracted &&
				IsClosed(RemPipeMesh2) &&
				std::abs(ComputeMeshVolume(RemPipeMesh2) - (5520000.0 - 312000.0)) < 1.0 &&
				!MeshCutSolidIntersectsVolume(*RemPipe2, InsideHole, 0.001f),
				"Repeated pipe cut must preserve existing through-hole and previous cut");
		}

		// Disconnected closed chunks: L-wall + cube sitting in its notch without touching
		FStaticMeshData Chunks = LWall;
		auto NotchCube = FGeometryGenerator::CreateCube(60.0f, FVector4(1, 1, 1, 1));
		NotchCube->Translate(FVector(150.0f, 150.0f, 50.0f));
		const uint32 PrevIndices = static_cast<uint32>(Chunks.Indices.Num());
		Chunks.Append(*NotchCube);
		Chunks.MaterialSlots.Add({"NotchCube"});
		Chunks.Sections.Add({PrevIndices, static_cast<uint32>(NotchCube->Indices.Num()), 2});
		Chunks.AABB = {FVector(0, 0, 0), FVector(200, 200, 100)};

		const FMeshCutSolidInitResult ChunkInit = CreateMeshCutSolidFromClosedMesh(Chunks);
		bPassed &= Check(ChunkInit.IsValid() && !ChunkInit.bUsedSingleConvexCell,
			"Disconnected chunks must initialize into valid multi-cell solid");
		if (ChunkInit.IsValid())
		{
			FStaticMeshData RebuiltChunks;
			int32 ChunksCutSlot = INDEX_NONE;
			bPassed &= Check(BuildMeshFromMeshCutSolid(*ChunkInit.Solid, RebuiltChunks, ChunksCutSlot) &&
				ChunksCutSlot == INDEX_NONE && IsClosed(RebuiltChunks) &&
				std::abs(ComputeMeshVolume(RebuiltChunks) - (3000000.0 + 216000.0)) < 1.0,
				"Disconnected chunks must preserve total volume and closed boundary");

			const FPlane GapPlane[] = {{{1, 0, 0}, -102}, {{-1, 0, 0}, 118}, {{0, 1, 0}, -102},
				{{0, -1, 0}, 118}, {{0, 0, 1}, -10}, {{0, 0, -1}, 90}};
			std::shared_ptr<const FMeshCutSolid> RemChunks;
			FStaticMeshData RemChunksMesh;
			int32 RemChunksSlot = INDEX_NONE;
			bPassed &= Check(!MeshCutSolidIntersectsVolume(*ChunkInit.Solid, GapPlane, 0.001f) &&
				SubtractVolumeFromMeshCutSolid(*ChunkInit.Solid, GapPlane, 0.001f, RemChunks, RemChunksMesh,
					RemChunksSlot) == EMeshSubtractResult::Unchanged,
				"Cutting empty gap between disconnected chunks must be unchanged");

			const FPlane CutCubeOnly[] = {{{1, 0, 0}, -105}, {{-1, 0, 0}, 150}, {{0, 1, 0}, -105},
				{{0, -1, 0}, 190}, {{0, 0, 1}, 0}, {{0, 0, -1}, 100}};
			FMeshCutIntersection ChunkCap;
			bPassed &= Check(SubtractVolumeFromMeshCutSolid(*ChunkInit.Solid, CutCubeOnly, 0.001f, RemChunks,
				RemChunksMesh, RemChunksSlot, &ChunkCap) == EMeshSubtractResult::Subtracted &&
				IsClosed(RemChunksMesh) && IsClosed(ChunkCap.Mesh) &&
				std::abs(ComputeMeshVolume(RemChunksMesh) - (3000000.0 + 216000.0 - 30.0 * 60.0 * 60.0)) < 1.0 &&
				std::abs(ComputeMeshVolume(ChunkCap.Mesh) - 30.0 * 60.0 * 60.0) < 1.0,
				"Cutting one disconnected chunk must keep exact volume sum and closed boundaries");
		}

		// Direct overload SubtractVolumeFromMeshCutSolid(Source, nullptr, ...) on concave input
		{
			std::shared_ptr<const FMeshCutSolid> DirectSolid;
			FStaticMeshData DirectMesh;
			int32 DirectCutSlot = INDEX_NONE;
			const FPlane DirectCut{{1, 0, 0}, -50};
			bPassed &= Check(SubtractVolumeFromMeshCutSolid(LWall, nullptr, {&DirectCut, 1}, 0.001f, DirectSolid,
				DirectMesh, DirectCutSlot) == EMeshSubtractResult::Subtracted && DirectSolid &&
				IsClosed(DirectMesh) && std::abs(ComputeMeshVolume(DirectMesh) - 1000000.0) < 1.0,
				"Direct overload with nullptr solid must initialize and cut concave source mesh");
		}
	}

	// Slice 3: Representative imported .fbx.bin assets
	{
		auto ResolveAssetPath = [](const char* RelativePath) -> FString {
			for (const char* Prefix : {"", "../../"})
			{
				const std::filesystem::path Candidate = std::filesystem::path(Prefix) / RelativePath;
				if (std::filesystem::exists(Candidate))
					return Candidate.string();
			}
			return {};
		};

		for (const char* AssetRelPath : {
			"MyProject/Content/Models/Stage1Props/Prop_TVModern_Static.fbx.bin",
			"MyProject/Content/Models/Stage1Props/Prop_Books_Static.fbx.bin"})
		{
			const FString AssetPath = ResolveAssetPath(AssetRelPath);
			bPassed &= Check(!AssetPath.empty(), "Representative imported asset file must exist");
			if (AssetPath.empty())
				continue;

			FFbxBakedMesh Baked;
			FString ReadError;
			bPassed &= Check(FFbxMeshBake::Read(AssetPath, Baked, ReadError),
				"Representative imported asset must load via FFbxMeshBake::Read");
			if (!Baked.StaticMesh.Vertices.IsEmpty())
			{
				const double SourceVolume = ComputeMeshVolume(Baked.StaticMesh);
				const FMeshCutSolidInitResult Init = CreateMeshCutSolidFromClosedMesh(Baked.StaticMesh);
				bPassed &= Check(Init.IsValid() && !Init.bUsedSingleConvexCell &&
					GetMeshCutSolidCellCount(*Init.Solid) >= 2,
					"Imported concave asset must decompose into multiple convex cells");
				if (Init.IsValid())
				{
					FStaticMeshData Rebuilt;
					int32 RebuiltCutSlot = INDEX_NONE;
					bPassed &= Check(BuildMeshFromMeshCutSolid(*Init.Solid, Rebuilt, RebuiltCutSlot) &&
						RebuiltCutSlot == INDEX_NONE && IsClosed(Rebuilt, true) &&
						std::abs(ComputeMeshVolume(Rebuilt) - SourceVolume) < 1.0 &&
						Rebuilt.MaterialSlots.Num() >= Baked.StaticMesh.MaterialSlots.Num(),
						"Rebuilt imported asset must preserve closed volume, materials, and hide internal faces");

					const FVector Center = (Baked.StaticMesh.AABB.Min + Baked.StaticMesh.AABB.Max) * 0.5f;
					const FPlane MidCut{{0, 1, 0}, -Center.Y};
					std::shared_ptr<const FMeshCutSolid> RemSolid;
					FStaticMeshData RemMesh;
					int32 RemCutSlot = INDEX_NONE;
					FMeshCutIntersection Inter;
					bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Init.Solid, {&MidCut, 1}, 0.001f, RemSolid,
						RemMesh, RemCutSlot, &Inter) == EMeshSubtractResult::Subtracted &&
						IsClosed(RemMesh, true) && IsClosed(Inter.Mesh, true) &&
						std::abs((ComputeMeshVolume(RemMesh) + ComputeMeshVolume(Inter.Mesh)) - SourceVolume) < 1.0 &&
						RemMesh.MaterialSlots.Num() >= Baked.StaticMesh.MaterialSlots.Num() &&
						Inter.Mesh.MaterialSlots.Num() >= Baked.StaticMesh.MaterialSlots.Num(),
						"Cutting imported concave asset must preserve volume sum, closed surfaces, and material slots");

					const FPlane TouchingBottom{{0, 0, -1}, Baked.StaticMesh.AABB.Min.Z};
					bPassed &= Check(!MeshCutSolidIntersectsVolume(*Init.Solid, {&TouchingBottom, 1}, 0.001f) &&
						SubtractVolumeFromMeshCutSolid(*Init.Solid, {&TouchingBottom, 1}, 0.001f, RemSolid, RemMesh,
							RemCutSlot) == EMeshSubtractResult::Unchanged,
						"Boundary-touching plane on imported asset must be unchanged");
				}
			}
		}

		const FString RugPath = ResolveAssetPath("MyProject/Content/Models/Stage1Props/Prop_RugRect_Static.fbx.bin");
		if (!RugPath.empty())
		{
			FFbxBakedMesh RugBaked;
			FString ReadError;
			if (FFbxMeshBake::Read(RugPath, RugBaked, ReadError))
			{
				const FMeshCutSolidInitResult RugInit = CreateMeshCutSolidFromClosedMesh(RugBaked.StaticMesh);
				bPassed &= Check(RugInit.IsValid() && RugInit.bUsedSingleConvexCell &&
					GetMeshCutSolidCellCount(*RugInit.Solid) == 1,
					"Imported convex asset must use single-cell fast path");
			}
		}

		const FString OpenAssetPath = ResolveAssetPath("MyProject/Content/Models/GlassBlockWall/GlassBlockWall_Static.fbx.bin");
		if (!OpenAssetPath.empty())
		{
			FFbxBakedMesh OpenBaked;
			FString ReadError;
			if (FFbxMeshBake::Read(OpenAssetPath, OpenBaked, ReadError))
			{
				const FMeshCutSolidInitResult OpenInit = CreateMeshCutSolidFromClosedMesh(OpenBaked.StaticMesh);
				bPassed &= Check(!OpenInit.IsValid() && OpenInit.Error == EMeshCutSolidInitError::OpenOrNonManifold &&
					!OpenInit.ErrorMessage.empty(),
					"Imported open/non-manifold asset must report explicit initialization error");
			}
		}
	}

	// Slice 4: initial solids shared by every instance of one source geometry
	{
		const FStaticMeshData LWall = MakeLWallMesh();
		FMeshCutSolidCache Cache;
		bPassed &= Check(!Cache.IsBuilt(), "A new cache must not build before first use");
		const std::shared_ptr<const FMeshCutSolid> Shared = Cache.GetOrCreate(LWall).Solid;
		bPassed &= Check(Cache.IsBuilt() && Shared && Cache.GetOrCreate(LWall).Solid == Shared,
			"Repeated lookups must return the same immutable initial solid");

		const FPlane CrossCut[] = {{{1, 0, 0}, -50}, {{-1, 0, 0}, 150}, {{0, 1, 0}, -20},
			{{0, -1, 0}, 150}, {{0, 0, 1}, 10}, {{0, 0, -1}, 110}};
		std::shared_ptr<const FMeshCutSolid> FirstInstance;
		FStaticMeshData FirstMesh;
		int32 FirstSlot = INDEX_NONE;
		FStaticMeshData SharedMesh;
		int32 SharedSlot = INDEX_NONE;
		bPassed &= Check(Shared && SubtractVolumeFromMeshCutSolid(*Shared, CrossCut, 0.001f, FirstInstance, FirstMesh,
			FirstSlot) == EMeshSubtractResult::Subtracted && FirstInstance != Shared &&
			MeshCutSolidIntersectsVolume(*Cache.GetOrCreate(LWall).Solid, CrossCut, 0.001f) &&
			BuildMeshFromMeshCutSolid(*Shared, SharedMesh, SharedSlot) &&
			std::abs(ComputeMeshVolume(SharedMesh) - 3000000.0) < 1.0,
			"Cutting one instance must leave the shared initial solid intact for other instances");

		Cache.Invalidate();
		bPassed &= Check(!Cache.IsBuilt(), "Invalidation must drop the cached solid");
		const FMeshCutSolidInitResult& Updated = Cache.GetOrCreate(MakeThroughPipeMesh());
		FStaticMeshData UpdatedMesh;
		int32 UpdatedSlot = INDEX_NONE;
		bPassed &= Check(Updated.IsValid() && Updated.Solid != Shared &&
			BuildMeshFromMeshCutSolid(*Updated.Solid, UpdatedMesh, UpdatedSlot) &&
			std::abs(ComputeMeshVolume(UpdatedMesh) - 6000000.0) < 1.0,
			"After invalidation the cache must rebuild from the updated geometry");

		Cache.Invalidate();
		const FStaticMeshData Empty{};
		const FMeshCutSolidInitResult& Failure = Cache.GetOrCreate(Empty);
		bPassed &= Check(!Failure.IsValid() && Failure.Error == EMeshCutSolidInitError::InvalidMeshData &&
			Cache.IsBuilt() && !Cache.GetOrCreate(Empty).IsValid(),
			"Initialization failures must be cached with their reason until invalidated");

		// Repeat orthogonal cutting on both captured piece and remainder while preserving hole and sibling instance
		FMeshCutSolidCache PipeCache;
		const FStaticMeshData Pipe = MakeThroughPipeMesh();
		const std::shared_ptr<const FMeshCutSolid> PipeShared = PipeCache.GetOrCreate(Pipe).Solid;
		const FPlane FirstCut{{1, 0, 0}, 0};
		std::shared_ptr<const FMeshCutSolid> PipeRem1;
		FStaticMeshData PipeRemMesh1;
		int32 PipeSlot1 = INDEX_NONE;
		FMeshCutIntersection PipeCap1;
		bPassed &= Check(PipeShared && SubtractVolumeFromMeshCutSolid(*PipeShared, {&FirstCut, 1}, 0.001f, PipeRem1,
			PipeRemMesh1, PipeSlot1, &PipeCap1) == EMeshSubtractResult::Subtracted &&
			PipeCap1.Solid && IsClosed(PipeRemMesh1, true) && IsClosed(PipeCap1.Mesh, true) &&
			std::abs(ComputeMeshVolume(PipeRemMesh1) - 3000000.0) < 1.0 &&
			std::abs(ComputeMeshVolume(PipeCap1.Mesh) - 3000000.0) < 1.0,
			"First cut on cached pipe solid must split piece and remainder cleanly");

		const FPlane SecondOrthogonalCut{{0, 1, 0}, 0};
		std::shared_ptr<const FMeshCutSolid> PipeRem2;
		FStaticMeshData PipeRemMesh2;
		int32 PipeSlot2 = INDEX_NONE;
		std::shared_ptr<const FMeshCutSolid> PieceRem2;
		FStaticMeshData PieceRemMesh2;
		int32 PieceSlot2 = INDEX_NONE;
		const FPlane InsideHole[] = {{{1, 0, 0}, 40}, {{-1, 0, 0}, 40}, {{0, 1, 0}, 40},
			{{0, -1, 0}, 40}, {{0, 0, 1}, -10}, {{0, 0, -1}, 190}};
		FStaticMeshData UntouchedPipeMesh;
		int32 UntouchedPipeSlot = INDEX_NONE;
		bPassed &= Check(SubtractVolumeFromMeshCutSolid(*PipeRem1, {&SecondOrthogonalCut, 1}, 0.001f, PipeRem2,
			PipeRemMesh2, PipeSlot2) == EMeshSubtractResult::Subtracted &&
			SubtractVolumeFromMeshCutSolid(*PipeCap1.Solid, {&SecondOrthogonalCut, 1}, 0.001f, PieceRem2,
			PieceRemMesh2, PieceSlot2) == EMeshSubtractResult::Subtracted &&
			IsClosed(PipeRemMesh2, true) && IsClosed(PieceRemMesh2, true) &&
			std::abs(ComputeMeshVolume(PipeRemMesh2) - 1500000.0) < 1.0 &&
			std::abs(ComputeMeshVolume(PieceRemMesh2) - 1500000.0) < 1.0 &&
			!MeshCutSolidIntersectsVolume(*PipeRem2, InsideHole, 0.001f) &&
			!MeshCutSolidIntersectsVolume(*PieceRem2, InsideHole, 0.001f) &&
			PipeCache.GetOrCreate(Pipe).Solid == PipeShared &&
			BuildMeshFromMeshCutSolid(*PipeShared, UntouchedPipeMesh, UntouchedPipeSlot) &&
			std::abs(ComputeMeshVolume(UntouchedPipeMesh) - 6000000.0) < 1.0,
			"Orthogonal re-cutting of remainder and piece must preserve previous hole and untouched sibling instance");

		// Compound convex hulls on repeatedly cut concave solid must respect hole & timing output (#64, #65)
		FMeshCutTiming CutTiming{};
		std::shared_ptr<const FMeshCutSolid> PipeRem3;
		FStaticMeshData PipeRemMesh3;
		int32 PipeSlot3 = INDEX_NONE;
		const FPlane ThirdZCut{{0, 0, 1}, -100.0f};
		bPassed &= Check(SubtractVolumeFromMeshCutSolid(*PipeRem2, {&ThirdZCut, 1}, 0.001f, PipeRem3,
			PipeRemMesh3, PipeSlot3, nullptr, &CutTiming) == EMeshSubtractResult::Subtracted &&
			CutTiming.CellCutMs >= 0.0 && CutTiming.BoundaryBuildMs >= 0.0,
			"SubtractVolumeFromMeshCutSolid must populate non-negative FMeshCutTiming");
		const TArray<TArray<FVector>> Hulls = GetMeshCutSolidConvexHulls(*PipeRem3);
		bool bHullsValid = Hulls.Num() == GetMeshCutSolidCellCount(*PipeRem3) && !Hulls.IsEmpty();
		bool bHoleClear = true;
		for (const auto& Hull : Hulls)
		{
			if (Hull.Num() < 4)
			{
				bHullsValid = false;
				break;
			}
			FVector MinP = Hull[0], MaxP = Hull[0];
			for (const FVector& P : Hull)
			{
				if (!std::isfinite(P.X) || !std::isfinite(P.Y) || !std::isfinite(P.Z))
					bHullsValid = false;
				MinP.X = std::min(MinP.X, P.X); MinP.Y = std::min(MinP.Y, P.Y); MinP.Z = std::min(MinP.Z, P.Z);
				MaxP.X = std::max(MaxP.X, P.X); MaxP.Y = std::max(MaxP.Y, P.Y); MaxP.Z = std::max(MaxP.Z, P.Z);
			}
			// Center of pipe hole (0, 0, 50) must not be strictly inside any single convex hull AABB
			if (MinP.X < -1.0f && MaxP.X > 1.0f && MinP.Y < -1.0f && MaxP.Y > 1.0f &&
				MinP.Z < 50.0f && MaxP.Z > 50.0f)
				bHoleClear = false;
		}
		bPassed &= Check(bHullsValid && bHoleClear,
			"Compound convex hulls of repeatedly cut concave pipe must be valid and keep the internal hole clear");
	}

	// Slice 5: CDT preprocessing, convex cell merging, .kcutsolid round-trip, and high-poly imported assets
	{
		// 5a. Seam vertex welding + cleanable degenerate triangle + greedy merge cell count
		FStaticMeshData DirtyLWall = MakeLWallMesh();
		DirtyLWall.Vertices[DirtyLWall.Indices[0]].Position.X += 1e-5f;
		const uint32 DegA = DirtyLWall.Indices[DirtyLWall.Sections[1].StartIndex];
		const uint32 DegB = DirtyLWall.Indices[DirtyLWall.Sections[1].StartIndex + 1];
		DirtyLWall.Indices.Add(DegA);
		DirtyLWall.Indices.Add(DegA);
		DirtyLWall.Indices.Add(DegB);
		DirtyLWall.Sections[1].IndexCount += 3;

		const FMeshCutSolidInitResult DirtyInit = CreateMeshCutSolidFromClosedMesh(DirtyLWall);
		bPassed &= Check(DirtyInit.IsValid() && !DirtyInit.bUsedSingleConvexCell &&
			GetMeshCutSolidCellCount(*DirtyInit.Solid) >= 2 &&
			GetMeshCutSolidCellCount(*DirtyInit.Solid) <= 6,
			"CDT preprocessing + greedy cell merging must clean seam/degenerate L-wall into <= 6 convex cells");
		if (DirtyInit.IsValid())
		{
			FStaticMeshData RebuiltDirty;
			int32 DirtySlot = INDEX_NONE;
			bPassed &= Check(BuildMeshFromMeshCutSolid(*DirtyInit.Solid, RebuiltDirty, DirtySlot) &&
				IsClosed(RebuiltDirty) && std::abs(ComputeMeshVolume(RebuiltDirty) - 3000000.0) < 1.0,
				"Preprocessed L-wall solid must preserve closed volume");

			const FPlane CrossCut[] = {{{1, 0, 0}, -50}, {{-1, 0, 0}, 150}, {{0, 1, 0}, -20},
				{{0, -1, 0}, 150}, {{0, 0, 1}, 10}, {{0, 0, -1}, 110}};
			std::shared_ptr<const FMeshCutSolid> RemSolid;
			FStaticMeshData RemMesh;
			int32 RemSlot = INDEX_NONE;
			FMeshCutIntersection Capture;
			bPassed &= Check(SubtractVolumeFromMeshCutSolid(*DirtyInit.Solid, CrossCut, 0.001f, RemSolid, RemMesh,
				RemSlot, &Capture) == EMeshSubtractResult::Subtracted &&
				IsClosed(RemMesh) && IsClosed(Capture.Mesh) &&
				std::abs((ComputeMeshVolume(RemMesh) + ComputeMeshVolume(Capture.Mesh)) - 3000000.0) < 1.0,
				"Preprocessed CDT solid must slice accurately with exact volume sum");
		}

		// Through-pipe greedy cell merging must stay compact
		const FMeshCutSolidInitResult PipeMergedInit = CreateMeshCutSolidFromClosedMesh(MakeThroughPipeMesh());
		bPassed &= Check(PipeMergedInit.IsValid() && GetMeshCutSolidCellCount(*PipeMergedInit.Solid) <= 12,
			"Through-pipe greedy convex cell merging must produce <= 12 cells");

		// 5b. Binary .kcutsolid save / peek / load / hash invalidation round-trip
		if (DirtyInit.IsValid())
		{
			const std::filesystem::path BakePath = std::filesystem::temp_directory_path() / "kurisu_test_lwall.kcutsolid";
			std::error_code EC;
			std::filesystem::remove(BakePath, EC);

			const uint64 Hash = ComputeMeshCutGeometryHash(DirtyLWall);
			bPassed &= Check(SaveBakedMeshCutSolid(BakePath, *DirtyInit.Solid, Hash),
				"SaveBakedMeshCutSolid must write binary .kcutsolid file");

			int32 PeekCells = 0;
			bool bIsStale = true;
			bPassed &= Check(PeekBakedMeshCutSolidHeader(BakePath, Hash, PeekCells, bIsStale) &&
				!bIsStale && PeekCells == GetMeshCutSolidCellCount(*DirtyInit.Solid),
				"PeekBakedMeshCutSolidHeader must report valid non-stale cell count");

			std::shared_ptr<const FMeshCutSolid> LoadedSolid;
			bPassed &= Check(LoadBakedMeshCutSolid(BakePath, Hash, DirtyLWall, LoadedSolid) && LoadedSolid &&
				GetMeshCutSolidCellCount(*LoadedSolid) == GetMeshCutSolidCellCount(*DirtyInit.Solid),
				"LoadBakedMeshCutSolid must restore exact cell count");

			if (LoadedSolid)
			{
				FStaticMeshData LoadedRebuilt;
				int32 LoadedSlot = INDEX_NONE;
				std::shared_ptr<const FMeshCutSolid> CutLoaded;
				FStaticMeshData CutLoadedMesh;
				int32 CutLoadedSlot = INDEX_NONE;
				const FPlane HalfCut{{1, 0, 0}, -100};
				bPassed &= Check(BuildMeshFromMeshCutSolid(*LoadedSolid, LoadedRebuilt, LoadedSlot) &&
					IsClosed(LoadedRebuilt) && std::abs(ComputeMeshVolume(LoadedRebuilt) - 3000000.0) < 1.0 &&
					SubtractVolumeFromMeshCutSolid(*LoadedSolid, {&HalfCut, 1}, 0.001f, CutLoaded,
						CutLoadedMesh, CutLoadedSlot) == EMeshSubtractResult::Subtracted &&
					IsClosed(CutLoadedMesh),
					"Loaded .kcutsolid must rebuild closed boundary and support runtime slicing");
			}

			FStaticMeshData MutatedLWall = DirtyLWall;
			MutatedLWall.Vertices[0].Position.Z += 1.0f;
			const uint64 MutatedHash = ComputeMeshCutGeometryHash(MutatedLWall);
			std::shared_ptr<const FMeshCutSolid> RejectedSolid;
			bPassed &= Check(MutatedHash != Hash &&
				PeekBakedMeshCutSolidHeader(BakePath, MutatedHash, PeekCells, bIsStale) && bIsStale &&
				!LoadBakedMeshCutSolid(BakePath, MutatedHash, MutatedLWall, RejectedSolid) && !RejectedSolid,
				"Mutated geometry hash must mark .kcutsolid stale and reject loading");

			std::filesystem::remove(BakePath, EC);
		}

		// 5c. High-poly / curved imported .fbx.bin assets
		auto ResolveAssetPath = [](const char* RelativePath) -> FString {
			for (const char* Prefix : {"", "../../"})
			{
				const std::filesystem::path Candidate = std::filesystem::path(Prefix) / RelativePath;
				if (std::filesystem::exists(Candidate))
					return Candidate.string();
			}
			return {};
		};

		for (const char* HighPolyAsset : {
			"MyProject/Content/Models/Teleporter/Teleporter_Box_Static.fbx.bin",
			"MyProject/Content/Models/Teleporter/Teleporter_Static.fbx.bin",
			"MyProject/Content/Models/ArchWall/ArchWall_Static.fbx.bin"})
		{
			const FString AssetPath = ResolveAssetPath(HighPolyAsset);
			bPassed &= Check(!AssetPath.empty(), HighPolyAsset);
			if (AssetPath.empty())
				continue;

			FFbxBakedMesh Baked;
			FString ReadError;
			if (!Check(FFbxMeshBake::Read(AssetPath, Baked, ReadError), HighPolyAsset))
			{
				bPassed = false;
				continue;
			}
			const FMeshCutSolidInitResult Init = CreateMeshCutSolidFromClosedMesh(Baked.StaticMesh);
			if (!Init.IsValid())
			{
				std::cerr << "High-poly CDT init failed for " << HighPolyAsset
					<< " (Error=" << static_cast<int>(Init.Error) << "): " << Init.ErrorMessage << '\n';
				bPassed = false;
				continue;
			}
			std::cout << "[CDT] " << HighPolyAsset << ": tris=" << (Baked.StaticMesh.Indices.Num() / 3)
				<< ", cells=" << GetMeshCutSolidCellCount(*Init.Solid) << '\n';

			FStaticMeshData Rebuilt;
			int32 RebuiltSlot = INDEX_NONE;
			const FVector Center = (Baked.StaticMesh.AABB.Min + Baked.StaticMesh.AABB.Max) * 0.5f;
			const FPlane MidCut{{0, 0, 1}, -Center.Z};
			std::shared_ptr<const FMeshCutSolid> RemSolid;
			FStaticMeshData RemMesh;
			int32 RemSlot = INDEX_NONE;
			FMeshCutIntersection Inter;
			bPassed &= Check(BuildMeshFromMeshCutSolid(*Init.Solid, Rebuilt, RebuiltSlot) &&
				IsClosed(Rebuilt, true) &&
				SubtractVolumeFromMeshCutSolid(*Init.Solid, {&MidCut, 1}, 0.001f, RemSolid,
					RemMesh, RemSlot, &Inter) == EMeshSubtractResult::Subtracted &&
				IsClosed(RemMesh, true) && IsClosed(Inter.Mesh, true),
				HighPolyAsset);
		}
	}

	// Non-destructive intersection extraction (IntersectVolumeWithMeshCutSolid)
	{
		const FStaticMeshData LShape = MakeLWallMesh();
		const FMeshCutSolidInitResult LInit = CreateMeshCutSolidFromClosedMesh(LShape);
		bPassed &= Check(LInit.IsValid(), "L-wall fixture must build valid FMeshCutSolid");
		if (LInit.IsValid())
		{
			const int32 OriginalCells = GetMeshCutSolidCellCount(*LInit.Solid);
			FStaticMeshData BeforeRebuilt;
			int32 BeforeSlot = INDEX_NONE;
			bPassed &= Check(BuildMeshFromMeshCutSolid(*LInit.Solid, BeforeRebuilt, BeforeSlot),
				"L-wall solid must rebuild before intersection");
			const double BeforeVol = ComputeMeshVolume(BeforeRebuilt);

			// Intersecting box covering part of L-wall notch corner (X, Y in [20, 150], Z in [10, 90])
			const FPlane PartialBox[] = {
				{{1, 0, 0}, -20}, {{-1, 0, 0}, 150},
				{{0, 1, 0}, -20}, {{0, -1, 0}, 150},
				{{0, 0, 1}, -10}, {{0, 0, -1}, 90}
			};
			FMeshCutIntersection Inter;
			FMeshCutTiming Timing;
			const EMeshSubtractResult Status = IntersectVolumeWithMeshCutSolid(
				*LInit.Solid, PartialBox, 0.001f, Inter, &Timing);
			bPassed &= Check(Status == EMeshSubtractResult::Subtracted &&
				Inter.Solid != nullptr &&
				Inter.Solid.get() != LInit.Solid.get() &&
				IsClosed(Inter.Mesh, true) &&
				GetMeshCutSolidCellCount(*Inter.Solid) > 0,
				"IntersectVolumeWithMeshCutSolid must extract closed intersection from concave solid");

			FStaticMeshData AfterRebuilt;
			int32 AfterSlot = INDEX_NONE;
			bPassed &= Check(GetMeshCutSolidCellCount(*LInit.Solid) == OriginalCells &&
				BuildMeshFromMeshCutSolid(*LInit.Solid, AfterRebuilt, AfterSlot) &&
				std::abs(ComputeMeshVolume(AfterRebuilt) - BeforeVol) < 0.5,
				"IntersectVolumeWithMeshCutSolid must leave input solid completely untouched");

			// Disjoint volume must return Unchanged
			const FPlane FarBox[] = {
				{{1, 0, 0}, -1000}, {{-1, 0, 0}, 1200},
				{{0, 1, 0}, 50}, {{0, -1, 0}, 50},
				{{0, 0, 1}, 50}, {{0, 0, -1}, 50}
			};
			FMeshCutIntersection EmptyInter;
			bPassed &= Check(IntersectVolumeWithMeshCutSolid(*LInit.Solid, FarBox, 0.001f, EmptyInter) ==
				EMeshSubtractResult::Unchanged && EmptyInter.Solid == nullptr &&
				EmptyInter.Mesh.Vertices.IsEmpty(),
				"IntersectVolumeWithMeshCutSolid must return Unchanged for non-intersecting volume");
		}
	}
	return bPassed ? 0 : 1;
}
