#include "EnginePCH.h"
#include "Render/MeshCutCDT.h"

#define TETLIBRARY
#ifdef PI
#pragma push_macro("PI")
#undef PI
#include "tetgen.h"
#pragma pop_macro("PI")
#else
#include "tetgen.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <queue>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace
{
using FPosKey = std::tuple<float, float, float>;
using FUndirectedEdge = std::pair<int32, int32>;
using FTriKey = std::tuple<int32, int32, int32>;

struct FInputTri
{
	int32 V[3] = {0, 0, 0};
	FVertex Corners[3];
	int32 Section = 0;
};

struct FPreprocessedMesh
{
	std::vector<FVector> Positions;
	std::vector<FInputTri> Triangles;
};

struct FEdgeStats
{
	int32 Count = 0;
	int32 Direction = 0;
};

bool IsFiniteVec3(const FVector& V)
{
	return std::isfinite(V.X) && std::isfinite(V.Y) && std::isfinite(V.Z);
}

FVertex SanitizeVertex(FVertex V)
{
	if (!IsFiniteVec3(V.Normal))
		V.Normal = FVector(0.0f, 0.0f, 1.0f);
	if (!std::isfinite(V.Tangent.X) || !std::isfinite(V.Tangent.Y) ||
		!std::isfinite(V.Tangent.Z) || !std::isfinite(V.Tangent.W))
		V.Tangent = FVector4(1.0f, 0.0f, 0.0f, 1.0f);
	if (!std::isfinite(V.UV.X) || !std::isfinite(V.UV.Y))
		V.UV = FVector2(0.0f, 0.0f);
	if (!std::isfinite(V.Color.X) || !std::isfinite(V.Color.Y) ||
		!std::isfinite(V.Color.Z) || !std::isfinite(V.Color.W))
		V.Color = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
	return V;
}

FPosKey MakePosKey(const FVector& P)
{
	return {P.X, P.Y, P.Z};
}

FUndirectedEdge MakeUndirectedEdge(int32 A, int32 B)
{
	return A < B ? FUndirectedEdge(A, B) : FUndirectedEdge(B, A);
}

FTriKey MakeSortedTriKey(int32 A, int32 B, int32 C)
{
	if (A > B) std::swap(A, B);
	if (B > C) std::swap(B, C);
	if (A > B) std::swap(A, B);
	return {A, B, C};
}

double SignedVolumeTimesSix(const std::vector<FVector>& Positions, const std::vector<FInputTri>& Tris)
{
	if (Tris.empty())
		return 0.0;
	const FVector Origin = Positions[Tris[0].V[0]];
	double Sum = 0.0;
	for (const FInputTri& Tri : Tris)
	{
		const FVector& A = Positions[Tri.V[0]];
		const FVector& B = Positions[Tri.V[1]];
		const FVector& C = Positions[Tri.V[2]];
		const double Ax = static_cast<double>(A.X) - Origin.X;
		const double Ay = static_cast<double>(A.Y) - Origin.Y;
		const double Az = static_cast<double>(A.Z) - Origin.Z;
		const double Bx = static_cast<double>(B.X) - Origin.X;
		const double By = static_cast<double>(B.Y) - Origin.Y;
		const double Bz = static_cast<double>(B.Z) - Origin.Z;
		const double Cx = static_cast<double>(C.X) - Origin.X;
		const double Cy = static_cast<double>(C.Y) - Origin.Y;
		const double Cz = static_cast<double>(C.Z) - Origin.Z;
		Sum += Ax * (By * Cz - Bz * Cy) + Ay * (Bz * Cx - Bx * Cz) + Az * (Bx * Cy - By * Cx);
	}
	return Sum;
}

double TriangleDoubleAreaSq(const FVector& A, const FVector& B, const FVector& C)
{
	const double Bx = static_cast<double>(B.X) - A.X;
	const double By = static_cast<double>(B.Y) - A.Y;
	const double Bz = static_cast<double>(B.Z) - A.Z;
	const double Cx = static_cast<double>(C.X) - A.X;
	const double Cy = static_cast<double>(C.Y) - A.Y;
	const double Cz = static_cast<double>(C.Z) - A.Z;
	const double Nx = By * Cz - Bz * Cy;
	const double Ny = Bz * Cx - Bx * Cz;
	const double Nz = Bx * Cy - By * Cx;
	return Nx * Nx + Ny * Ny + Nz * Nz;
}

FVertex InterpolateTriangleVertex(const FInputTri& Tri, const FVector& Point)
{
	float BestDistSq = std::numeric_limits<float>::max();
	int32 BestCorner = 0;
	for (int32 i = 0; i < 3; ++i)
	{
		const float DistSq = (Tri.Corners[i].Position - Point).SizeSquared();
		if (DistSq < BestDistSq)
		{
			BestDistSq = DistSq;
			BestCorner = i;
		}
	}
	if (BestDistSq <= 1e-10f)
	{
		FVertex Exact = Tri.Corners[BestCorner];
		Exact.Position = Point;
		return Exact;
	}

	const FVector& P0 = Tri.Corners[0].Position;
	const FVector& P1 = Tri.Corners[1].Position;
	const FVector& P2 = Tri.Corners[2].Position;
	const FVector V0 = P1 - P0;
	const FVector V1 = P2 - P0;
	const FVector V2 = Point - P0;
	const double D00 = FVector::Dot(V0, V0);
	const double D01 = FVector::Dot(V0, V1);
	const double D11 = FVector::Dot(V1, V1);
	const double D20 = FVector::Dot(V2, V0);
	const double D21 = FVector::Dot(V2, V1);
	const double Denom = D00 * D11 - D01 * D01;

	double B1 = 0.0;
	double B2 = 0.0;
	if (std::abs(Denom) > 1e-20)
	{
		B1 = (D11 * D20 - D01 * D21) / Denom;
		B2 = (D00 * D21 - D01 * D20) / Denom;
	}
	const double B0 = 1.0 - B1 - B2;
	const float W0 = static_cast<float>(B0);
	const float W1 = static_cast<float>(B1);
	const float W2 = static_cast<float>(B2);

	const FVertex& C0 = Tri.Corners[0];
	const FVertex& C1 = Tri.Corners[1];
	const FVertex& C2 = Tri.Corners[2];

	FVertex Out;
	Out.Position = Point;
	Out.Normal = (C0.Normal * W0 + C1.Normal * W1 + C2.Normal * W2).GetSafeNormal();
	if (Out.Normal.SizeSquared() <= 0.0f)
		Out.Normal = C0.Normal;

	const FVector TangentXYZ = (FVector(C0.Tangent.X, C0.Tangent.Y, C0.Tangent.Z) * W0 +
		FVector(C1.Tangent.X, C1.Tangent.Y, C1.Tangent.Z) * W1 +
		FVector(C2.Tangent.X, C2.Tangent.Y, C2.Tangent.Z) * W2).GetSafeNormal();
	const float TangentSign = Tri.Corners[BestCorner].Tangent.W;
	Out.Tangent = TangentXYZ.SizeSquared() > 0.0f
		? FVector4(TangentXYZ.X, TangentXYZ.Y, TangentXYZ.Z, TangentSign)
		: Tri.Corners[BestCorner].Tangent;
	Out.UV = C0.UV * W0 + C1.UV * W1 + C2.UV * W2;
	Out.Color = C0.Color * W0 + C1.Color * W1 + C2.Color * W2;
	return Out;
}

bool CheckClosedManifold(const std::vector<FInputTri>& Tris)
{
	if (Tris.empty())
		return false;
	std::map<FUndirectedEdge, FEdgeStats> Edges;
	for (const FInputTri& Tri : Tris)
	{
		for (int32 e = 0; e < 3; ++e)
		{
			const int32 A = Tri.V[e];
			const int32 B = Tri.V[(e + 1) % 3];
			if (A == B)
				return false;
			const bool bForward = A < B;
			FEdgeStats& Stat = Edges[bForward ? FUndirectedEdge(A, B) : FUndirectedEdge(B, A)];
			++Stat.Count;
			Stat.Direction += bForward ? 1 : -1;
		}
	}
	return std::all_of(Edges.begin(), Edges.end(), [](const auto& Item) {
		return Item.second.Count == 2 && Item.second.Direction == 0;
	});
}

void CleanDegenerateTriangles(const std::vector<FVector>& Positions, std::vector<FInputTri>& Tris, float AreaEpsSq,
	float SnapTol)
{
	Tris.erase(std::remove_if(Tris.begin(), Tris.end(), [](const FInputTri& T) {
		return T.V[0] == T.V[1] || T.V[1] == T.V[2] || T.V[2] == T.V[0];
	}), Tris.end());

	for (int32 Pass = 0; Pass < 4; ++Pass)
	{
		bool bModified = false;
		std::map<std::pair<int32, int32>, int32> DirectedEdgeToTri;
		for (int32 i = 0; i < static_cast<int32>(Tris.size()); ++i)
		{
			const FInputTri& T = Tris[i];
			if (T.V[0] == T.V[1] || T.V[1] == T.V[2] || T.V[2] == T.V[0])
				continue;
			for (int32 e = 0; e < 3; ++e)
				DirectedEdgeToTri.try_emplace({T.V[e], T.V[(e + 1) % 3]}, i);
		}

		std::vector<uint8> Removed(Tris.size(), 0);
		std::vector<FInputTri> Added;
		for (int32 i = 0; i < static_cast<int32>(Tris.size()); ++i)
		{
			if (Removed[i])
				continue;
			const FInputTri& T = Tris[i];
			const double AreaSq = TriangleDoubleAreaSq(Positions[T.V[0]], Positions[T.V[1]], Positions[T.V[2]]);
			if (AreaSq > static_cast<double>(AreaEpsSq))
				continue;

			int32 LongestEdge = 0;
			float MaxLenSq = -1.0f;
			for (int32 e = 0; e < 3; ++e)
			{
				const float LenSq = (Positions[T.V[(e + 1) % 3]] - Positions[T.V[e]]).SizeSquared();
				if (LenSq > MaxLenSq)
				{
					MaxLenSq = LenSq;
					LongestEdge = e;
				}
			}
			if (MaxLenSq <= 0.0f)
			{
				Removed[i] = 1;
				bModified = true;
				continue;
			}
			const int32 A = T.V[LongestEdge];
			const int32 B = T.V[(LongestEdge + 1) % 3];
			const int32 M = T.V[(LongestEdge + 2) % 3];

			const FVector Dir = Positions[B] - Positions[A];
			const float Alpha = FVector::Dot(Positions[M] - Positions[A], Dir) / MaxLenSq;
			const float PerpSq = (Positions[M] - (Positions[A] + Dir * Alpha)).SizeSquared();
			if (Alpha <= 0.0f || Alpha >= 1.0f || PerpSq > SnapTol * SnapTol)
				continue;

			const auto It = DirectedEdgeToTri.find({B, A});
			if (It == DirectedEdgeToTri.end())
				continue;
			const int32 NeighborIdx = It->second;
			if (NeighborIdx == i || Removed[NeighborIdx])
				continue;

			const FInputTri& N = Tris[NeighborIdx];
			int32 OppEdge = -1;
			for (int32 e = 0; e < 3; ++e)
			{
				if (N.V[e] == B && N.V[(e + 1) % 3] == A)
				{
					OppEdge = e;
					break;
				}
			}
			if (OppEdge < 0)
				continue;
			const int32 C = N.V[(OppEdge + 2) % 3];
			if (C == M || C == A || C == B)
				continue;

			const FVertex MidVert = InterpolateTriangleVertex(N, Positions[M]);
			FInputTri Split1;
			Split1.V[0] = N.V[OppEdge];
			Split1.V[1] = M;
			Split1.V[2] = C;
			Split1.Corners[0] = N.Corners[OppEdge];
			Split1.Corners[1] = MidVert;
			Split1.Corners[2] = N.Corners[(OppEdge + 2) % 3];
			Split1.Section = N.Section;

			FInputTri Split2;
			Split2.V[0] = M;
			Split2.V[1] = N.V[(OppEdge + 1) % 3];
			Split2.V[2] = C;
			Split2.Corners[0] = MidVert;
			Split2.Corners[1] = N.Corners[(OppEdge + 1) % 3];
			Split2.Corners[2] = N.Corners[(OppEdge + 2) % 3];
			Split2.Section = N.Section;

			Removed[i] = 1;
			Removed[NeighborIdx] = 1;
			Added.push_back(std::move(Split1));
			Added.push_back(std::move(Split2));
			bModified = true;
		}

		if (!bModified)
			break;

		std::vector<FInputTri> NextTris;
		NextTris.reserve(Tris.size() + Added.size());
		for (size_t i = 0; i < Tris.size(); ++i)
		{
			if (!Removed[i])
				NextTris.push_back(std::move(Tris[i]));
		}
		for (FInputTri& Tri : Added)
			NextTris.push_back(std::move(Tri));
		Tris = std::move(NextTris);
	}
}

bool WeldAndCleanMesh(const FStaticMeshData& Source, float WeldEps, float Extent, FPreprocessedMesh& OutMesh)
{
	OutMesh.Positions.clear();
	OutMesh.Triangles.clear();

	std::vector<FVector> ExactPositions;
	std::map<FPosKey, int32> ExactMap;
	auto GetExactId = [&](const FVector& P) -> int32 {
		const auto [It, Inserted] = ExactMap.try_emplace(MakePosKey(P), static_cast<int32>(ExactPositions.size()));
		if (Inserted)
			ExactPositions.push_back(P);
		return It->second;
	};

	std::vector<FInputTri> RawTris;
	RawTris.reserve(Source.Indices.Num() / 3);
	for (int32 SectionIdx = 0; SectionIdx < Source.Sections.Num(); ++SectionIdx)
	{
		const FStaticMeshSection& Sec = Source.Sections[SectionIdx];
		for (uint32 i = Sec.StartIndex; i < Sec.StartIndex + Sec.IndexCount; i += 3)
		{
			FInputTri Tri;
			Tri.Section = SectionIdx;
			for (int32 k = 0; k < 3; ++k)
			{
				const FVertex Clean = SanitizeVertex(Source.Vertices[Source.Indices[i + k]]);
				Tri.Corners[k] = Clean;
				Tri.V[k] = GetExactId(Clean.Position);
			}
			RawTris.push_back(Tri);
		}
	}

	if (WeldEps <= 0.0f)
	{
		OutMesh.Positions = std::move(ExactPositions);
		OutMesh.Triangles = std::move(RawTris);
		const float AreaEpsSq = std::max(Extent * Extent * 1e-12f, 1e-18f);
		const float SnapTol = std::max(Extent * 1e-6f, 1e-7f);
		CleanDegenerateTriangles(OutMesh.Positions, OutMesh.Triangles, AreaEpsSq, SnapTol);
		return CheckClosedManifold(OutMesh.Triangles);
	}

	const int32 N = static_cast<int32>(ExactPositions.size());
	std::vector<int32> Parent(N);
	for (int32 i = 0; i < N; ++i)
		Parent[i] = i;

	auto FindRoot = [&](int32 x) {
		while (Parent[x] != x)
		{
			Parent[x] = Parent[Parent[x]];
			x = Parent[x];
		}
		return x;
	};

	const double CellSize = static_cast<double>(WeldEps);
	struct FCellKey
	{
		int64 X, Y, Z;
		bool operator==(const FCellKey& Other) const { return X == Other.X && Y == Other.Y && Z == Other.Z; }
	};
	struct FCellHash
	{
		size_t operator()(const FCellKey& K) const
		{
			size_t H = static_cast<size_t>(K.X) * 73856093ull;
			H ^= static_cast<size_t>(K.Y) * 19349663ull;
			H ^= static_cast<size_t>(K.Z) * 83492791ull;
			return H;
		}
	};

	std::unordered_map<FCellKey, std::vector<int32>, FCellHash> Grid;
	Grid.reserve(N);
	auto ToCell = [CellSize](const FVector& P) -> FCellKey {
		return {
			static_cast<int64>(std::floor(static_cast<double>(P.X) / CellSize)),
			static_cast<int64>(std::floor(static_cast<double>(P.Y) / CellSize)),
			static_cast<int64>(std::floor(static_cast<double>(P.Z) / CellSize))
		};
	};

	const float WeldEpsSq = WeldEps * WeldEps;
	for (int32 i = 0; i < N; ++i)
	{
		const FVector& P = ExactPositions[i];
		const FCellKey Base = ToCell(P);
		for (int64 dx = -1; dx <= 1; ++dx)
		{
			for (int64 dy = -1; dy <= 1; ++dy)
			{
				for (int64 dz = -1; dz <= 1; ++dz)
				{
					const auto It = Grid.find({Base.X + dx, Base.Y + dy, Base.Z + dz});
					if (It == Grid.end())
						continue;
					for (int32 Other : It->second)
					{
						if ((ExactPositions[Other] - P).SizeSquared() <= WeldEpsSq)
						{
							const int32 R1 = FindRoot(i);
							const int32 R2 = FindRoot(Other);
							if (R1 != R2)
							{
								const int32 Keep = std::min(R1, R2);
								const int32 Drop = std::max(R1, R2);
								Parent[Drop] = Keep;
							}
						}
					}
				}
			}
		}
		Grid[Base].push_back(i);
	}

	std::vector<int32> Remap(N, -1);
	for (int32 i = 0; i < N; ++i)
	{
		const int32 Root = FindRoot(i);
		if (Remap[Root] < 0)
		{
			Remap[Root] = static_cast<int32>(OutMesh.Positions.size());
			OutMesh.Positions.push_back(ExactPositions[Root]);
		}
		Remap[i] = Remap[Root];
	}

	for (FInputTri& Tri : RawTris)
	{
		for (int32 k = 0; k < 3; ++k)
		{
			Tri.V[k] = Remap[Tri.V[k]];
			Tri.Corners[k].Position = OutMesh.Positions[Tri.V[k]];
		}
		OutMesh.Triangles.push_back(std::move(Tri));
	}

	const float AreaEpsSq = std::max(WeldEpsSq * WeldEpsSq, Extent * Extent * 1e-12f);
	CleanDegenerateTriangles(OutMesh.Positions, OutMesh.Triangles, AreaEpsSq, WeldEps);
	return CheckClosedManifold(OutMesh.Triangles);
}

std::vector<std::vector<int32>> SplitConnectedTriangleComponents(const std::vector<FInputTri>& Tris)
{
	std::map<FUndirectedEdge, std::vector<int32>> EdgeToTris;
	for (int32 i = 0; i < static_cast<int32>(Tris.size()); ++i)
	{
		for (int32 e = 0; e < 3; ++e)
			EdgeToTris[MakeUndirectedEdge(Tris[i].V[e], Tris[i].V[(e + 1) % 3])].push_back(i);
	}

	std::vector<uint8> Visited(Tris.size(), 0);
	std::vector<std::vector<int32>> Components;
	for (int32 Start = 0; Start < static_cast<int32>(Tris.size()); ++Start)
	{
		if (Visited[Start])
			continue;
		Visited[Start] = 1;
		std::vector<int32> Comp;
		std::queue<int32> Queue;
		Queue.push(Start);
		while (!Queue.empty())
		{
			const int32 Cur = Queue.front();
			Queue.pop();
			Comp.push_back(Cur);
			for (int32 e = 0; e < 3; ++e)
			{
				const FUndirectedEdge Edge = MakeUndirectedEdge(Tris[Cur].V[e], Tris[Cur].V[(e + 1) % 3]);
				for (int32 Next : EdgeToTris[Edge])
				{
					if (!Visited[Next])
					{
						Visited[Next] = 1;
						Queue.push(Next);
					}
				}
			}
		}
		Components.push_back(std::move(Comp));
	}
	return Components;
}

bool IsTriangleSetConvex(const std::vector<FVector>& Positions, const std::vector<FInputTri>& Tris, float Tolerance)
{
	std::vector<int32> UniqueVertIds;
	UniqueVertIds.reserve(Tris.size() * 3);
	for (const FInputTri& T : Tris)
	{
		UniqueVertIds.push_back(T.V[0]);
		UniqueVertIds.push_back(T.V[1]);
		UniqueVertIds.push_back(T.V[2]);
	}
	std::sort(UniqueVertIds.begin(), UniqueVertIds.end());
	UniqueVertIds.erase(std::unique(UniqueVertIds.begin(), UniqueVertIds.end()), UniqueVertIds.end());

	for (const FInputTri& Face : Tris)
	{
		const FVector& A = Positions[Face.V[0]];
		const FVector& B = Positions[Face.V[1]];
		const FVector& C = Positions[Face.V[2]];
		const double Nx = static_cast<double>(B.Y - A.Y) * (C.Z - A.Z) - static_cast<double>(B.Z - A.Z) * (C.Y - A.Y);
		const double Ny = static_cast<double>(B.Z - A.Z) * (C.X - A.X) - static_cast<double>(B.X - A.X) * (C.Z - A.Z);
		const double Nz = static_cast<double>(B.X - A.X) * (C.Y - A.Y) - static_cast<double>(B.Y - A.Y) * (C.X - A.X);
		const double Len = std::sqrt(Nx * Nx + Ny * Ny + Nz * Nz);
		if (Len <= 1e-18)
			continue;
		const double Ux = Nx / Len;
		const double Uy = Ny / Len;
		const double Uz = Nz / Len;
		const double D = -(Ux * A.X + Uy * A.Y + Uz * A.Z);
		for (int32 Vid : UniqueVertIds)
		{
			const FVector& P = Positions[Vid];
			if (Ux * P.X + Uy * P.Y + Uz * P.Z + D > Tolerance)
				return false;
		}
	}
	return true;
}

bool IsPointInsideMesh(const std::vector<FVector>& Positions, const std::vector<FInputTri>& Tris, const FVector& Point)
{
	double WindingSum = 0.0;
	for (const FInputTri& Tri : Tris)
	{
		const FVector& P0 = Positions[Tri.V[0]];
		const FVector& P1 = Positions[Tri.V[1]];
		const FVector& P2 = Positions[Tri.V[2]];
		const double Ax = static_cast<double>(P0.X) - Point.X;
		const double Ay = static_cast<double>(P0.Y) - Point.Y;
		const double Az = static_cast<double>(P0.Z) - Point.Z;
		const double Bx = static_cast<double>(P1.X) - Point.X;
		const double By = static_cast<double>(P1.Y) - Point.Y;
		const double Bz = static_cast<double>(P1.Z) - Point.Z;
		const double Cx = static_cast<double>(P2.X) - Point.X;
		const double Cy = static_cast<double>(P2.Y) - Point.Y;
		const double Cz = static_cast<double>(P2.Z) - Point.Z;

		const double La = std::sqrt(Ax * Ax + Ay * Ay + Az * Az);
		const double Lb = std::sqrt(Bx * Bx + By * By + Bz * Bz);
		const double Lc = std::sqrt(Cx * Cx + Cy * Cy + Cz * Cz);
		if (La < 1e-12 || Lb < 1e-12 || Lc < 1e-12)
			continue;

		const double Det = Ax * (By * Cz - Bz * Cy) + Ay * (Bz * Cx - Bx * Cz) + Az * (Bx * Cy - By * Cx);
		const double AB = Ax * Bx + Ay * By + Az * Bz;
		const double BC = Bx * Cx + By * Cy + Bz * Cz;
		const double CA = Cx * Ax + Cy * Ay + Cz * Az;
		const double Denom = La * Lb * Lc + AB * Lc + BC * La + CA * Lb;
		WindingSum += 2.0 * std::atan2(Det, Denom);
	}
	return WindingSum > 2.0 * 3.14159265358979323846;
}

struct FCandidateFace
{
	int32 V[3] = {0, 0, 0};
	int32 OwnerCell = -1;
	int32 TwinFace = -1;
	int32 OriginalTri = -1;
	int32 Interface = 0;
	double Nx = 0.0;
	double Ny = 0.0;
	double Nz = 0.0;
	double D = 0.0;
	double Area = 0.0;
};

struct FCellNode
{
	std::vector<int32> Faces;
	std::vector<int32> UniqueVerts;
	int32 Generation = 0;
	bool bAlive = true;
};

bool ComputePlaneAndArea(const std::vector<FVector>& Points, const int32 V[3], double& OutNx, double& OutNy,
	double& OutNz, double& OutD, double& OutArea)
{
	const FVector& A = Points[V[0]];
	const FVector& B = Points[V[1]];
	const FVector& C = Points[V[2]];
	const double Ux = static_cast<double>(B.X) - A.X;
	const double Uy = static_cast<double>(B.Y) - A.Y;
	const double Uz = static_cast<double>(B.Z) - A.Z;
	const double Vx = static_cast<double>(C.X) - A.X;
	const double Vy = static_cast<double>(C.Y) - A.Y;
	const double Vz = static_cast<double>(C.Z) - A.Z;
	const double Cx = Uy * Vz - Uz * Vy;
	const double Cy = Uz * Vx - Ux * Vz;
	const double Cz = Ux * Vy - Uy * Vx;
	const double Len = std::sqrt(Cx * Cx + Cy * Cy + Cz * Cz);
	if (Len <= 1e-18)
		return false;
	OutNx = Cx / Len;
	OutNy = Cy / Len;
	OutNz = Cz / Len;
	OutD = -(OutNx * A.X + OutNy * A.Y + OutNz * A.Z);
	OutArea = 0.5 * Len;
	return true;
}

void MakeInternalFaceAttributes(const FVector& A, const FVector& B, const FVector& C,
	const FVector& Normal, FVertex OutVerts[3])
{
	const FVector Axis = std::abs(Normal.Z) < 0.9f ? FVector(0.0f, 0.0f, 1.0f) : FVector(0.0f, 1.0f, 0.0f);
	const FVector U = FVector::Cross(Axis, Normal).GetSafeNormal();
	const FVector V = FVector::Cross(Normal, U);
	const FVector TangentXYZ = U.SizeSquared() > 0.0f ? U : FVector(1.0f, 0.0f, 0.0f);
	const FVector Pos[3] = {A, B, C};
	for (int32 i = 0; i < 3; ++i)
	{
		OutVerts[i].Position = Pos[i];
		OutVerts[i].Normal = Normal;
		OutVerts[i].Tangent = FVector4(TangentXYZ.X, TangentXYZ.Y, TangentXYZ.Z, 1.0f);
		OutVerts[i].UV = FVector2(FVector::Dot(Pos[i], U) * 0.01f, FVector::Dot(Pos[i], V) * 0.01f);
		OutVerts[i].Color = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
	}
}

bool CanMergeCells(const std::vector<FVector>& Points, const std::vector<FCandidateFace>& Faces,
	const FCellNode& CellA, const FCellNode& CellB, int32 IndexA, int32 IndexB, double ConvexTol,
	std::vector<int32>& OutSurvivingFaces, std::vector<int32>& OutMergedVerts)
{
	constexpr size_t MaxMergedVerts = 64;
	constexpr size_t MaxMergedFaces = 128;

	OutSurvivingFaces.clear();
	std::vector<int32> FacesFromA;
	std::vector<int32> FacesFromB;
	FacesFromA.reserve(CellA.Faces.size());
	FacesFromB.reserve(CellB.Faces.size());

	for (int32 FaceIdx : CellA.Faces)
	{
		const FCandidateFace& F = Faces[FaceIdx];
		if (F.TwinFace >= 0 && Faces[F.TwinFace].OwnerCell == IndexB)
			continue;
		FacesFromA.push_back(FaceIdx);
	}
	for (int32 FaceIdx : CellB.Faces)
	{
		const FCandidateFace& F = Faces[FaceIdx];
		if (F.TwinFace >= 0 && Faces[F.TwinFace].OwnerCell == IndexA)
			continue;
		FacesFromB.push_back(FaceIdx);
	}

	if (FacesFromA.size() + FacesFromB.size() < 4 || FacesFromA.size() + FacesFromB.size() > MaxMergedFaces)
		return false;

	OutMergedVerts.clear();
	OutMergedVerts.reserve(CellA.UniqueVerts.size() + CellB.UniqueVerts.size());
	std::set_union(CellA.UniqueVerts.begin(), CellA.UniqueVerts.end(),
		CellB.UniqueVerts.begin(), CellB.UniqueVerts.end(), std::back_inserter(OutMergedVerts));
	if (OutMergedVerts.size() > MaxMergedVerts)
		return false;

	for (int32 FaceIdx : FacesFromA)
	{
		const FCandidateFace& F = Faces[FaceIdx];
		for (int32 Vid : CellB.UniqueVerts)
		{
			const FVector& P = Points[Vid];
			const double Dist = F.Nx * P.X + F.Ny * P.Y + F.Nz * P.Z + F.D;
			if (Dist > ConvexTol)
				return false;
		}
	}
	for (int32 FaceIdx : FacesFromB)
	{
		const FCandidateFace& F = Faces[FaceIdx];
		for (int32 Vid : CellA.UniqueVerts)
		{
			const FVector& P = Points[Vid];
			const double Dist = F.Nx * P.X + F.Ny * P.Y + F.Nz * P.Z + F.D;
			if (Dist > ConvexTol)
				return false;
		}
	}

	OutSurvivingFaces.reserve(FacesFromA.size() + FacesFromB.size());
	OutSurvivingFaces.insert(OutSurvivingFaces.end(), FacesFromA.begin(), FacesFromA.end());
	OutSurvivingFaces.insert(OutSurvivingFaces.end(), FacesFromB.begin(), FacesFromB.end());

	std::map<FUndirectedEdge, FEdgeStats> EdgeCheck;
	for (int32 FaceIdx : OutSurvivingFaces)
	{
		const FCandidateFace& F = Faces[FaceIdx];
		for (int32 e = 0; e < 3; ++e)
		{
			const int32 U = F.V[e];
			const int32 V = F.V[(e + 1) % 3];
			const bool bForward = U < V;
			FEdgeStats& Stat = EdgeCheck[bForward ? FUndirectedEdge(U, V) : FUndirectedEdge(V, U)];
			++Stat.Count;
			Stat.Direction += bForward ? 1 : -1;
		}
	}
	return std::all_of(EdgeCheck.begin(), EdgeCheck.end(), [](const auto& Item) {
		return Item.second.Count == 2 && Item.second.Direction == 0;
	});
}

int32 FindBestMatchingInputTri(const std::vector<FVector>& Positions, const std::vector<FInputTri>& CompTris,
	const FVector& A, const FVector& B, const FVector& C, const FVector& OutNormal)
{
	const FVector Centroid = (A + B + C) / 3.0f;
	int32 BestTri = 0;
	double BestScore = std::numeric_limits<double>::max();
	for (int32 i = 0; i < static_cast<int32>(CompTris.size()); ++i)
	{
		const FInputTri& T = CompTris[i];
		const FVector& P0 = Positions[T.V[0]];
		const FVector& P1 = Positions[T.V[1]];
		const FVector& P2 = Positions[T.V[2]];
		const FVector N = FVector::Cross(P1 - P0, P2 - P0).GetSafeNormal();
		if (FVector::Dot(N, OutNormal) < 0.9f)
			continue;
		const double PlaneDist = std::abs(FVector::Dot(Centroid - P0, N));
		const double CenterDistSq = (Centroid - (P0 + P1 + P2) / 3.0f).SizeSquared();
		const double Score = PlaneDist * 1000.0 + CenterDistSq;
		if (Score < BestScore)
		{
			BestScore = Score;
			BestTri = i;
		}
	}
	return BestTri;
}

bool DecomposeComponentWithTetGen(const std::vector<FVector>& CompPositions, const std::vector<FInputTri>& CompTris,
	int32 CapSection, float PositionTolerance, bool bFilterOutsideByWinding,
	int32& InOutNextInterface, TArray<TArray<FMeshCutCDTFace>>& OutCells, FString& OutErrorMessage)
{
	if (CompPositions.size() < 4 || CompTris.size() < 4)
	{
		OutErrorMessage = "Mesh component has too few vertices or triangles for CDT.";
		return false;
	}

	auto RunTetGenPass = [&](const char* Switches, std::unique_ptr<tetgenio>& OutIO) -> bool {
		tetgenio InIO;
		InIO.firstnumber = 0;
		InIO.numberofpoints = static_cast<int>(CompPositions.size());
		InIO.pointlist = new REAL[CompPositions.size() * 3];
		for (size_t i = 0; i < CompPositions.size(); ++i)
		{
			InIO.pointlist[i * 3 + 0] = static_cast<REAL>(CompPositions[i].X);
			InIO.pointlist[i * 3 + 1] = static_cast<REAL>(CompPositions[i].Y);
			InIO.pointlist[i * 3 + 2] = static_cast<REAL>(CompPositions[i].Z);
		}

		InIO.numberoffacets = static_cast<int>(CompTris.size());
		InIO.facetlist = new tetgenio::facet[CompTris.size()];
		InIO.facetmarkerlist = new int[CompTris.size()];
		for (size_t t = 0; t < CompTris.size(); ++t)
		{
			tetgenio::facet& Facet = InIO.facetlist[t];
			Facet.numberofpolygons = 1;
			Facet.polygonlist = new tetgenio::polygon[1];
			Facet.numberofholes = 0;
			Facet.holelist = nullptr;

			Facet.polygonlist[0].numberofvertices = 3;
			Facet.polygonlist[0].vertexlist = new int[3]{CompTris[t].V[0], CompTris[t].V[1], CompTris[t].V[2]};
			InIO.facetmarkerlist[t] = static_cast<int>(t + 1);
		}

		auto ResultIO = std::make_unique<tetgenio>();
		try
		{
			tetrahedralize(const_cast<char*>(Switches), &InIO, ResultIO.get());
		}
		catch (int ErrorCode)
		{
			OutErrorMessage = "TetGen failed with error code " + std::to_string(ErrorCode) + " (" + Switches + ").";
			return false;
		}
		catch (...)
		{
			OutErrorMessage = "TetGen threw an unknown exception.";
			return false;
		}

		if (ResultIO->numberofpoints < 4 || ResultIO->numberoftetrahedra <= 0 || !ResultIO->tetrahedronlist)
		{
			OutErrorMessage = "TetGen produced no tetrahedra.";
			return false;
		}
		OutIO = std::move(ResultIO);
		return true;
	};

	std::unique_ptr<tetgenio> OutIO;
	if (!RunTetGenPass("pYQJ", OutIO))
	{
		if (!RunTetGenPass("pQJ", OutIO))
			return false;
	}

	const int32 NumOutPts = OutIO->numberofpoints;
	std::vector<FVector> Points(NumOutPts);
	for (int32 i = 0; i < NumOutPts; ++i)
	{
		const FVector OutPt(
			static_cast<float>(OutIO->pointlist[i * 3 + 0]),
			static_cast<float>(OutIO->pointlist[i * 3 + 1]),
			static_cast<float>(OutIO->pointlist[i * 3 + 2]));
		if (i < static_cast<int32>(CompPositions.size()) &&
			(OutPt - CompPositions[i]).SizeSquared() <= 1e-8f)
		{
			Points[i] = CompPositions[i];
		}
		else
		{
			Points[i] = OutPt;
		}
	}

	std::map<FTriKey, int32> BoundaryTriToOrigTri;
	if (OutIO->trifacelist && OutIO->trifacemarkerlist)
	{
		for (int32 f = 0; f < OutIO->numberoftrifaces; ++f)
		{
			const int32 A = OutIO->trifacelist[f * 3 + 0];
			const int32 B = OutIO->trifacelist[f * 3 + 1];
			const int32 C = OutIO->trifacelist[f * 3 + 2];
			const int32 Marker = OutIO->trifacemarkerlist[f];
			if (A >= 0 && A < NumOutPts && B >= 0 && B < NumOutPts && C >= 0 && C < NumOutPts && Marker > 0)
				BoundaryTriToOrigTri.try_emplace(MakeSortedTriKey(A, B, C), Marker - 1);
		}
	}

	struct FTetRaw
	{
		int32 V[4] = {0, 0, 0, 0};
		bool bKeep = true;
	};
	const int32 Corners = std::max(OutIO->numberofcorners, 4);
	std::vector<FTetRaw> Tets;
	Tets.reserve(OutIO->numberoftetrahedra);
	for (int32 t = 0; t < OutIO->numberoftetrahedra; ++t)
	{
		const int32 P0 = OutIO->tetrahedronlist[t * Corners + 0];
		const int32 P1 = OutIO->tetrahedronlist[t * Corners + 1];
		const int32 P2 = OutIO->tetrahedronlist[t * Corners + 2];
		const int32 P3 = OutIO->tetrahedronlist[t * Corners + 3];
		if (P0 < 0 || P0 >= NumOutPts || P1 < 0 || P1 >= NumOutPts ||
			P2 < 0 || P2 >= NumOutPts || P3 < 0 || P3 >= NumOutPts)
			continue;

		const FVector& A = Points[P0];
		const FVector& B = Points[P1];
		const FVector& C = Points[P2];
		const FVector& D = Points[P3];
		const double Bx = static_cast<double>(B.X) - A.X;
		const double By = static_cast<double>(B.Y) - A.Y;
		const double Bz = static_cast<double>(B.Z) - A.Z;
		const double Cx = static_cast<double>(C.X) - A.X;
		const double Cy = static_cast<double>(C.Y) - A.Y;
		const double Cz = static_cast<double>(C.Z) - A.Z;
		const double Dx = static_cast<double>(D.X) - A.X;
		const double Dy = static_cast<double>(D.Y) - A.Y;
		const double Dz = static_cast<double>(D.Z) - A.Z;
		const double Vol6 = Bx * (Cy * Dz - Cz * Dy) + By * (Cz * Dx - Cx * Dz) + Bz * (Cx * Dy - Cy * Dx);
		if (std::abs(Vol6) <= 1e-18)
			continue;

		FTetRaw Tet;
		if (Vol6 > 0.0)
		{
			Tet.V[0] = P0;
			Tet.V[1] = P1;
			Tet.V[2] = P2;
			Tet.V[3] = P3;
		}
		else
		{
			Tet.V[0] = P0;
			Tet.V[1] = P2;
			Tet.V[2] = P1;
			Tet.V[3] = P3;
		}
		Tets.push_back(Tet);
	}

	if (Tets.empty())
	{
		OutErrorMessage = "TetGen produced only degenerate zero-volume tetrahedra.";
		return false;
	}

	// For nested hollow shells, flood-fill across non-boundary faces and discard exterior/cavity regions.
	if (bFilterOutsideByWinding)
	{
		std::map<FTriKey, std::vector<int32>> TriToTets;
		for (int32 t = 0; t < static_cast<int32>(Tets.size()); ++t)
		{
			const FTetRaw& Tet = Tets[t];
			const int32 F[4][3] = {
				{Tet.V[0], Tet.V[2], Tet.V[1]},
				{Tet.V[0], Tet.V[1], Tet.V[3]},
				{Tet.V[1], Tet.V[2], Tet.V[3]},
				{Tet.V[2], Tet.V[0], Tet.V[3]}
			};
			for (int32 k = 0; k < 4; ++k)
			{
				const FTriKey Key = MakeSortedTriKey(F[k][0], F[k][1], F[k][2]);
				if (BoundaryTriToOrigTri.find(Key) == BoundaryTriToOrigTri.end())
					TriToTets[Key].push_back(t);
			}
		}

		std::vector<uint8> Visited(Tets.size(), 0);
		for (int32 Start = 0; Start < static_cast<int32>(Tets.size()); ++Start)
		{
			if (Visited[Start])
				continue;
			Visited[Start] = 1;
			std::vector<int32> Region;
			std::queue<int32> Q;
			Q.push(Start);
			while (!Q.empty())
			{
				const int32 Cur = Q.front();
				Q.pop();
				Region.push_back(Cur);
				const FTetRaw& Tet = Tets[Cur];
				const int32 F[4][3] = {
					{Tet.V[0], Tet.V[2], Tet.V[1]},
					{Tet.V[0], Tet.V[1], Tet.V[3]},
					{Tet.V[1], Tet.V[2], Tet.V[3]},
					{Tet.V[2], Tet.V[0], Tet.V[3]}
				};
				for (int32 k = 0; k < 4; ++k)
				{
					const FTriKey Key = MakeSortedTriKey(F[k][0], F[k][1], F[k][2]);
					const auto It = TriToTets.find(Key);
					if (It == TriToTets.end())
						continue;
					for (int32 Next : It->second)
					{
						if (!Visited[Next])
						{
							Visited[Next] = 1;
							Q.push(Next);
						}
					}
				}
			}

			const FTetRaw& Sample = Tets[Region[0]];
			const FVector Centroid = (Points[Sample.V[0]] + Points[Sample.V[1]] +
				Points[Sample.V[2]] + Points[Sample.V[3]]) * 0.25f;
			const bool bInside = IsPointInsideMesh(CompPositions, CompTris, Centroid);
			if (!bInside)
			{
				for (int32 Idx : Region)
					Tets[Idx].bKeep = false;
			}
		}
	}

	std::vector<FCandidateFace> Faces;
	std::vector<FCellNode> Cells;
	std::map<FTriKey, std::vector<int32>> FaceKeyToFaceIdx;

	for (const FTetRaw& Tet : Tets)
	{
		if (!Tet.bKeep)
			continue;
		const int32 CellIdx = static_cast<int32>(Cells.size());
		FCellNode Node;
		// Outward-wound faces for positive-volume tet (V0, V1, V2, V3) where (V1-V0).((V2-V0)x(V3-V0)) > 0
		const int32 OutwardTris[4][3] = {
			{Tet.V[0], Tet.V[2], Tet.V[1]},
			{Tet.V[0], Tet.V[1], Tet.V[3]},
			{Tet.V[1], Tet.V[2], Tet.V[3]},
			{Tet.V[2], Tet.V[0], Tet.V[3]}
		};

		bool bCellDegenerate = false;
		const size_t BaseFaceCount = Faces.size();
		for (int32 k = 0; k < 4; ++k)
		{
			FCandidateFace Face;
			Face.V[0] = OutwardTris[k][0];
			Face.V[1] = OutwardTris[k][1];
			Face.V[2] = OutwardTris[k][2];
			Face.OwnerCell = CellIdx;
			if (!ComputePlaneAndArea(Points, Face.V, Face.Nx, Face.Ny, Face.Nz, Face.D, Face.Area))
			{
				bCellDegenerate = true;
				break;
			}
			const int32 FaceIdx = static_cast<int32>(Faces.size());
			Faces.push_back(Face);
			Node.Faces.push_back(FaceIdx);
		}
		if (bCellDegenerate)
		{
			Faces.resize(BaseFaceCount);
			continue;
		}
		for (int32 FaceIdx : Node.Faces)
		{
			const FCandidateFace& F = Faces[FaceIdx];
			FaceKeyToFaceIdx[MakeSortedTriKey(F.V[0], F.V[1], F.V[2])].push_back(FaceIdx);
		}
		Node.UniqueVerts = {Tet.V[0], Tet.V[1], Tet.V[2], Tet.V[3]};
		std::sort(Node.UniqueVerts.begin(), Node.UniqueVerts.end());
		Node.UniqueVerts.erase(std::unique(Node.UniqueVerts.begin(), Node.UniqueVerts.end()), Node.UniqueVerts.end());
		Cells.push_back(std::move(Node));
	}

	if (Cells.empty())
	{
		OutErrorMessage = "No interior tetrahedral cells remained after CDT.";
		return false;
	}

	// Link twin internal faces and tag exterior boundary faces with original triangle index.
	for (const auto& [Key, FaceList] : FaceKeyToFaceIdx)
	{
		if (FaceList.size() == 2)
		{
			const int32 F0 = FaceList[0];
			const int32 F1 = FaceList[1];
			Faces[F0].TwinFace = F1;
			Faces[F1].TwinFace = F0;
		}
		else if (FaceList.size() == 1)
		{
			const int32 F0 = FaceList[0];
			const auto It = BoundaryTriToOrigTri.find(Key);
			if (It != BoundaryTriToOrigTri.end())
			{
				Faces[F0].OriginalTri = It->second;
			}
			else
			{
				const FVector OutN(static_cast<float>(Faces[F0].Nx), static_cast<float>(Faces[F0].Ny),
					static_cast<float>(Faces[F0].Nz));
				Faces[F0].OriginalTri = FindBestMatchingInputTri(CompPositions, CompTris,
					Points[Faces[F0].V[0]], Points[Faces[F0].V[1]], Points[Faces[F0].V[2]], OutN);
			}
		}
		else
		{
			OutErrorMessage = "Unexpected non-manifold face sharing in CDT output.";
			return false;
		}
	}

	// Greedy adjacent convex cell merging
	struct FMergeCandidate
	{
		double Score = 0.0;
		int32 CellA = -1;
		int32 CellB = -1;
		int32 GenA = 0;
		int32 GenB = 0;
		bool operator<(const FMergeCandidate& Other) const { return Score < Other.Score; }
	};

	std::priority_queue<FMergeCandidate> Heap;
	auto EnqueueNeighborMerges = [&](int32 CellIdx) {
		const FCellNode& Cell = Cells[CellIdx];
		std::map<int32, double> NeighborSharedArea;
		for (int32 FaceIdx : Cell.Faces)
		{
			const int32 TwinIdx = Faces[FaceIdx].TwinFace;
			if (TwinIdx < 0)
				continue;
			const int32 NeighborCell = Faces[TwinIdx].OwnerCell;
			if (NeighborCell < 0 || NeighborCell == CellIdx || !Cells[NeighborCell].bAlive)
				continue;
			NeighborSharedArea[NeighborCell] += Faces[FaceIdx].Area;
		}
		for (const auto& [NeighborCell, SharedArea] : NeighborSharedArea)
		{
			const int32 A = std::min(CellIdx, NeighborCell);
			const int32 B = std::max(CellIdx, NeighborCell);
			Heap.push({SharedArea, A, B, Cells[A].Generation, Cells[B].Generation});
		}
	};

	for (int32 c = 0; c < static_cast<int32>(Cells.size()); ++c)
	{
		const FCellNode& Cell = Cells[c];
		std::map<int32, double> NeighborSharedArea;
		for (int32 FaceIdx : Cell.Faces)
		{
			const int32 TwinIdx = Faces[FaceIdx].TwinFace;
			if (TwinIdx < 0)
				continue;
			const int32 NeighborCell = Faces[TwinIdx].OwnerCell;
			if (NeighborCell > c)
				NeighborSharedArea[NeighborCell] += Faces[FaceIdx].Area;
		}
		for (const auto& [NeighborCell, SharedArea] : NeighborSharedArea)
			Heap.push({SharedArea, c, NeighborCell, Cells[c].Generation, Cells[NeighborCell].Generation});
	}

	const double ConvexTol = std::max<double>(PositionTolerance, 1e-6);
	std::vector<int32> SurvivingFaces;
	std::vector<int32> MergedVerts;
	while (!Heap.empty())
	{
		const FMergeCandidate Top = Heap.top();
		Heap.pop();
		FCellNode& CellA = Cells[Top.CellA];
		FCellNode& CellB = Cells[Top.CellB];
		if (!CellA.bAlive || !CellB.bAlive || CellA.Generation != Top.GenA || CellB.Generation != Top.GenB)
			continue;

		if (!CanMergeCells(Points, Faces, CellA, CellB, Top.CellA, Top.CellB, ConvexTol, SurvivingFaces, MergedVerts))
			continue;

		// Kill shared twin faces between A and B
		for (int32 FaceIdx : CellA.Faces)
		{
			const int32 TwinIdx = Faces[FaceIdx].TwinFace;
			if (TwinIdx >= 0 && Faces[TwinIdx].OwnerCell == Top.CellB)
			{
				Faces[FaceIdx].OwnerCell = -1;
				Faces[TwinIdx].OwnerCell = -1;
			}
		}
		for (int32 FaceIdx : SurvivingFaces)
			Faces[FaceIdx].OwnerCell = Top.CellA;

		CellA.Faces = std::move(SurvivingFaces);
		CellA.UniqueVerts = std::move(MergedVerts);
		++CellA.Generation;
		CellB.bAlive = false;
		CellB.Faces.clear();
		CellB.UniqueVerts.clear();

		EnqueueNeighborMerges(Top.CellA);
	}

	// Assign opposite interface IDs to all surviving internal twin pairs
	for (FCellNode& Cell : Cells)
	{
		if (!Cell.bAlive)
			continue;
		for (int32 FaceIdx : Cell.Faces)
		{
			FCandidateFace& F = Faces[FaceIdx];
			if (F.TwinFace < 0 || F.Interface != 0)
				continue;
			FCandidateFace& Twin = Faces[F.TwinFace];
			if (Twin.OwnerCell < 0)
				continue;
			const int32 Id = InOutNextInterface++;
			F.Interface = Id;
			Twin.Interface = -Id;
		}
	}

	// Emit final cells
	for (const FCellNode& Cell : Cells)
	{
		if (!Cell.bAlive)
			continue;
		TArray<FMeshCutCDTFace>& OutCell = OutCells.Emplace_GetRef();
		OutCell.Reserve(static_cast<int32>(Cell.Faces.size()));
		for (int32 FaceIdx : Cell.Faces)
		{
			const FCandidateFace& F = Faces[FaceIdx];
			FMeshCutCDTFace OutFace;
			OutFace.Interface = F.Interface;
			OutFace.Vertices.SetNum(3);

			if (F.TwinFace < 0)
			{
				const int32 OrigIdx = (F.OriginalTri >= 0 && F.OriginalTri < static_cast<int32>(CompTris.size()))
					? F.OriginalTri
					: 0;
				const FInputTri& OrigTri = CompTris[OrigIdx];
				OutFace.Section = OrigTri.Section;
				for (int32 k = 0; k < 3; ++k)
					OutFace.Vertices[k] = InterpolateTriangleVertex(OrigTri, Points[F.V[k]]);
			}
			else
			{
				OutFace.Section = CapSection;
				const FVector Normal(static_cast<float>(F.Nx), static_cast<float>(F.Ny), static_cast<float>(F.Nz));
				FVertex InternalVerts[3];
				MakeInternalFaceAttributes(Points[F.V[0]], Points[F.V[1]], Points[F.V[2]], Normal, InternalVerts);
				for (int32 k = 0; k < 3; ++k)
					OutFace.Vertices[k] = InternalVerts[k];
			}
			OutCell.Add(std::move(OutFace));
		}
	}

	return !OutCells.IsEmpty();
}
} // namespace

FMeshCutCDTResult DecomposeClosedMeshWithCDT(const FStaticMeshData& Source)
{
	FMeshCutCDTResult Result;

	FString ValidateError;
	if (!Source.Validate(ValidateError))
	{
		Result.Error = EMeshCutSolidInitError::InvalidMeshData;
		Result.ErrorMessage = std::move(ValidateError);
		return Result;
	}

	uint32 NextIndex = 0;
	for (const FStaticMeshSection& Section : Source.Sections)
	{
		if (Section.StartIndex != NextIndex || Section.IndexCount % 3 != 0 ||
			Section.IndexCount > static_cast<uint32>(Source.Indices.Num()) - NextIndex)
		{
			Result.Error = EMeshCutSolidInitError::InvalidMeshData;
			Result.ErrorMessage = "Mesh sections are not contiguous triangle ranges.";
			return Result;
		}
		NextIndex += Section.IndexCount;
	}

	FVector MinP(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
		std::numeric_limits<float>::max());
	FVector MaxP(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
		-std::numeric_limits<float>::max());
	for (uint32 i = 0; i < NextIndex; ++i)
	{
		const FVector& P = Source.Vertices[Source.Indices[i]].Position;
		if (!IsFiniteVec3(P))
		{
			Result.Error = EMeshCutSolidInitError::NonFiniteVertex;
			Result.ErrorMessage = "Mesh contains non-finite vertex position.";
			return Result;
		}
		MinP.X = std::min(MinP.X, P.X);
		MinP.Y = std::min(MinP.Y, P.Y);
		MinP.Z = std::min(MinP.Z, P.Z);
		MaxP.X = std::max(MaxP.X, P.X);
		MaxP.Y = std::max(MaxP.Y, P.Y);
		MaxP.Z = std::max(MaxP.Z, P.Z);
	}

	const float Extent = (MaxP - MinP).Size();
	if (!(Extent > 0.0f))
	{
		Result.Error = EMeshCutSolidInitError::NonPositiveVolume;
		Result.ErrorMessage = "Mesh has zero bounding extent.";
		return Result;
	}

	FPreprocessedMesh Preprocessed;
	if (!WeldAndCleanMesh(Source, 0.0f, Extent, Preprocessed))
	{
		const float WeldEps = std::max(Extent * 1e-5f, 1e-6f);
		if (!WeldAndCleanMesh(Source, WeldEps, Extent, Preprocessed))
		{
			Result.Error = EMeshCutSolidInitError::OpenOrNonManifold;
			Result.ErrorMessage = "Mesh is open or non-manifold.";
			return Result;
		}
	}

	if (!(SignedVolumeTimesSix(Preprocessed.Positions, Preprocessed.Triangles) > 0.0))
	{
		Result.Error = EMeshCutSolidInitError::NonPositiveVolume;
		Result.ErrorMessage = "Mesh has non-positive enclosed volume.";
		return Result;
	}

	const float PositionTolerance = Extent * std::numeric_limits<float>::epsilon() * 4.0f;
	Result.PositionTolerance = PositionTolerance;
	const int32 CapSection = Source.Sections.Num();

	const std::vector<std::vector<int32>> Components = SplitConnectedTriangleComponents(Preprocessed.Triangles);
	bool bAllPositive = true;
	std::vector<std::vector<FInputTri>> CompTrisList;
	std::vector<std::vector<FVector>> CompPosList;
	CompTrisList.reserve(Components.size());
	CompPosList.reserve(Components.size());

	for (const std::vector<int32>& Comp : Components)
	{
		std::vector<int32> VertRemap(Preprocessed.Positions.size(), -1);
		std::vector<FVector> LocalPositions;
		std::vector<FInputTri> LocalTris;
		LocalTris.reserve(Comp.size());
		for (int32 TriIdx : Comp)
		{
			FInputTri Tri = Preprocessed.Triangles[TriIdx];
			for (int32 k = 0; k < 3; ++k)
			{
				const int32 OldV = Tri.V[k];
				if (VertRemap[OldV] < 0)
				{
					VertRemap[OldV] = static_cast<int32>(LocalPositions.size());
					LocalPositions.push_back(Preprocessed.Positions[OldV]);
				}
				Tri.V[k] = VertRemap[OldV];
			}
			LocalTris.push_back(std::move(Tri));
		}
		if (!(SignedVolumeTimesSix(LocalPositions, LocalTris) > 0.0))
			bAllPositive = false;
		CompPosList.push_back(std::move(LocalPositions));
		CompTrisList.push_back(std::move(LocalTris));
	}

	if (bAllPositive)
	{
		for (size_t c = 0; c < CompTrisList.size(); ++c)
		{
			const std::vector<FVector>& LocalPositions = CompPosList[c];
			const std::vector<FInputTri>& LocalTris = CompTrisList[c];
			if (IsTriangleSetConvex(LocalPositions, LocalTris, PositionTolerance))
			{
				TArray<FMeshCutCDTFace>& SingleCell = Result.Cells.Emplace_GetRef();
				SingleCell.Reserve(static_cast<int32>(LocalTris.size()));
				for (const FInputTri& Tri : LocalTris)
				{
					FMeshCutCDTFace Face;
					Face.Section = Tri.Section;
					Face.Interface = 0;
					Face.Vertices.Add(Tri.Corners[0]);
					Face.Vertices.Add(Tri.Corners[1]);
					Face.Vertices.Add(Tri.Corners[2]);
					SingleCell.Add(std::move(Face));
				}
				continue;
			}

			if (!DecomposeComponentWithTetGen(LocalPositions, LocalTris, CapSection, PositionTolerance, false,
					Result.NextInterface, Result.Cells, Result.ErrorMessage))
			{
				Result.Cells.Empty();
				Result.Error = EMeshCutSolidInitError::DecompositionFailed;
				return Result;
			}
		}
	}
	else
	{
		if (!DecomposeComponentWithTetGen(Preprocessed.Positions, Preprocessed.Triangles, CapSection,
				PositionTolerance, true, Result.NextInterface, Result.Cells, Result.ErrorMessage))
		{
			Result.Cells.Empty();
			Result.Error = EMeshCutSolidInitError::DecompositionFailed;
			return Result;
		}
	}

	if (Result.Cells.IsEmpty())
	{
		Result.Error = EMeshCutSolidInitError::DecompositionFailed;
		if (Result.ErrorMessage.empty())
			Result.ErrorMessage = "CDT produced no convex cells.";
	}
	return Result;
}
