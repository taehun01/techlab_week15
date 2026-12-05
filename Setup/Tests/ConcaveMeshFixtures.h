#pragma once

// Closed concave meshes shared by the clipping and photo asset tests.

#include "Render/StaticMeshData.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace ConcaveMeshFixtures
{
using FPosition = std::tuple<float, float, float>;
using FEdge = std::pair<FPosition, FPosition>;

inline FPosition PositionKey(const FVector& P)
{
	return {P.X, P.Y, P.Z};
}

inline bool IsClosed(const FStaticMeshData& Mesh, bool bAllowSharedEdges = false)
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
	return !Edges.empty() && std::all_of(Edges.begin(), Edges.end(), [bAllowSharedEdges](const auto& Item) {
		return (bAllowSharedEdges || Item.second.first == 2) && Item.second.second == 0;
	});
}

inline double ComputeMeshVolume(const FStaticMeshData& Mesh)
{
	double VolumeTimesSix = 0.0;
	for (int32 Index = 0; Index < Mesh.Indices.Num(); Index += 3)
	{
		const FVector& A = Mesh.Vertices[Mesh.Indices[Index]].Position;
		const FVector& B = Mesh.Vertices[Mesh.Indices[Index + 1]].Position;
		const FVector& C = Mesh.Vertices[Mesh.Indices[Index + 2]].Position;
		VolumeTimesSix += static_cast<double>(A.X) * (static_cast<double>(B.Y) * C.Z - static_cast<double>(B.Z) * C.Y) +
			static_cast<double>(A.Y) * (static_cast<double>(B.Z) * C.X - static_cast<double>(B.X) * C.Z) +
			static_cast<double>(A.Z) * (static_cast<double>(B.X) * C.Y - static_cast<double>(B.Y) * C.X);
	}
	return VolumeTimesSix / 6.0;
}

inline FVector2 PlanarUV(const FVector& P)
{
	return FVector2(P.X * 0.01f + 0.25f, (P.Y + P.Z) * 0.01f + 0.5f);
}

inline void AddTriangle(FStaticMeshData& Mesh, const FVector& A, const FVector& B, const FVector& C,
	const FVector2& UVA, const FVector2& UVB, const FVector2& UVC)
{
	const FVector Normal = FVector::Cross(B - A, C - A).GetSafeNormal();
	const uint32 Base = static_cast<uint32>(Mesh.Vertices.Num());
	auto MakeVert = [&](const FVector& Pos, const FVector2& UV) {
		FVertex V;
		V.Position = Pos;
		V.Normal = Normal;
		V.UV = UV;
		V.Color = FVector4(1, 1, 1, 1);
		return V;
	};
	Mesh.Vertices.Add(MakeVert(A, UVA));
	Mesh.Vertices.Add(MakeVert(B, UVB));
	Mesh.Vertices.Add(MakeVert(C, UVC));
	Mesh.Indices.Add(Base);
	Mesh.Indices.Add(Base + 1);
	Mesh.Indices.Add(Base + 2);
}

inline void AddQuadWithPlanarUV(FStaticMeshData& Mesh, const FVector& A, const FVector& B, const FVector& C,
	const FVector& D)
{
	AddTriangle(Mesh, A, B, C, PlanarUV(A), PlanarUV(B), PlanarUV(C));
	AddTriangle(Mesh, A, C, D, PlanarUV(A), PlanarUV(C), PlanarUV(D));
}

// 200 x 200 x 100 L profile with the notch at X, Y in [100, 200]. Volume 3,000,000.
inline FStaticMeshData MakeLWallMesh()
{
	FStaticMeshData Mesh;
	Mesh.MaterialSlots.Add({"WallA"});
	Mesh.MaterialSlots.Add({"WallB"});
	const FVector2 Profile[6] = {{0, 0}, {200, 0}, {200, 100}, {100, 100}, {100, 200}, {0, 200}};

	// Section 0: bottom + first 3 side faces
	auto PBot = [&](int i) { return FVector(Profile[i].X, Profile[i].Y, 0.0f); };
	auto PTop = [&](int i) { return FVector(Profile[i].X, Profile[i].Y, 100.0f); };
	AddTriangle(Mesh, PBot(0), PBot(2), PBot(1), PlanarUV(PBot(0)), PlanarUV(PBot(2)), PlanarUV(PBot(1)));
	AddTriangle(Mesh, PBot(0), PBot(3), PBot(2), PlanarUV(PBot(0)), PlanarUV(PBot(3)), PlanarUV(PBot(2)));
	AddTriangle(Mesh, PBot(0), PBot(4), PBot(3), PlanarUV(PBot(0)), PlanarUV(PBot(4)), PlanarUV(PBot(3)));
	AddTriangle(Mesh, PBot(0), PBot(5), PBot(4), PlanarUV(PBot(0)), PlanarUV(PBot(5)), PlanarUV(PBot(4)));
	for (int i = 0; i < 3; ++i)
		AddQuadWithPlanarUV(Mesh, PBot(i), PBot((i + 1) % 6), PTop((i + 1) % 6), PTop(i));
	const uint32 Section0Count = static_cast<uint32>(Mesh.Indices.Num());
	Mesh.Sections.Add({0, Section0Count, 0});

	// Section 1: top + remaining 3 side faces
	AddTriangle(Mesh, PTop(0), PTop(1), PTop(2), PlanarUV(PTop(0)), PlanarUV(PTop(1)), PlanarUV(PTop(2)));
	AddTriangle(Mesh, PTop(0), PTop(2), PTop(3), PlanarUV(PTop(0)), PlanarUV(PTop(2)), PlanarUV(PTop(3)));
	AddTriangle(Mesh, PTop(0), PTop(3), PTop(4), PlanarUV(PTop(0)), PlanarUV(PTop(3)), PlanarUV(PTop(4)));
	AddTriangle(Mesh, PTop(0), PTop(4), PTop(5), PlanarUV(PTop(0)), PlanarUV(PTop(4)), PlanarUV(PTop(5)));
	for (int i = 3; i < 6; ++i)
		AddQuadWithPlanarUV(Mesh, PBot(i), PBot((i + 1) % 6), PTop((i + 1) % 6), PTop(i));
	Mesh.Sections.Add({Section0Count, static_cast<uint32>(Mesh.Indices.Num()) - Section0Count, 1});
	Mesh.AABB = {FVector(0, 0, 0), FVector(200, 200, 100)};
	return Mesh;
}

// 200 x 200 x 200 square pipe with a 100 x 100 hole along Z. Volume 6,000,000.
inline FStaticMeshData MakeThroughPipeMesh()
{
	FStaticMeshData Mesh;
	Mesh.MaterialSlots.Add({"PipeOuter"});
	Mesh.MaterialSlots.Add({"PipeInner"});
	const FVector2 Outer[4] = {{-100, -100}, {100, -100}, {100, 100}, {-100, 100}};
	const FVector2 Inner[4] = {{-50, -50}, {50, -50}, {50, 50}, {-50, 50}};
	auto OB = [&](int i) { return FVector(Outer[i].X, Outer[i].Y, 0.0f); };
	auto OT = [&](int i) { return FVector(Outer[i].X, Outer[i].Y, 200.0f); };
	auto IB = [&](int i) { return FVector(Inner[i].X, Inner[i].Y, 0.0f); };
	auto IT = [&](int i) { return FVector(Inner[i].X, Inner[i].Y, 200.0f); };

	for (int i = 0; i < 4; ++i)
	{
		const int n = (i + 1) % 4;
		AddQuadWithPlanarUV(Mesh, OB(i), IB(i), IB(n), OB(n));
		AddQuadWithPlanarUV(Mesh, OT(i), OT(n), IT(n), IT(i));
		AddQuadWithPlanarUV(Mesh, OB(i), OB(n), OT(n), OT(i));
	}
	const uint32 Section0Count = static_cast<uint32>(Mesh.Indices.Num());
	Mesh.Sections.Add({0, Section0Count, 0});
	for (int i = 0; i < 4; ++i)
	{
		const int n = (i + 1) % 4;
		AddQuadWithPlanarUV(Mesh, IB(n), IB(i), IT(i), IT(n));
	}
	Mesh.Sections.Add({Section0Count, static_cast<uint32>(Mesh.Indices.Num()) - Section0Count, 1});
	Mesh.AABB = {FVector(-100, -100, 0), FVector(100, 100, 200)};
	return Mesh;
}
}
