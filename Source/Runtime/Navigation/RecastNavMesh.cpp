#include "EnginePCH.h"
#include "Navigation/RecastNavMesh.h"
#include "Navigation/NavigationDebugData.h"

#include <Recast.h>
#include <DetourAlloc.h>
#include <DetourCommon.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <cmath>
#include <cstring>

namespace
{
	constexpr float DefaultCellSize = 25.0f;
	constexpr float CellHeight = 10.0f;
	constexpr unsigned short WalkFlag = 1;
	constexpr int MaxSearchNodes = 2048;
	constexpr int MaxPathPolygons = 512;

	FVector ToWorldPosition(const float* Position)
	{
		return FVector(Position[0], Position[2], Position[1]);
	}

	bool IsFinite(const FVector& Position)
	{
		return std::isfinite(Position.X) && std::isfinite(Position.Y) && std::isfinite(Position.Z);
	}

	// Detour는 타일 버퍼 내부를 직접 참조한다. 씬에서 읽은 타일은 초기화 전에 검증한다.
	bool IsValidSavedTile(const TArray<uint8>& Data)
	{
		if (Data.Num() < static_cast<int32>(sizeof(dtMeshHeader)))
			return false;

		const uint8* Bytes = Data.GetData();
		dtMeshHeader Header;
		std::memcpy(&Header, Bytes, sizeof(Header));
		if (Header.magic != DT_NAVMESH_MAGIC || Header.version != DT_NAVMESH_VERSION ||
			Header.x != 0 || Header.y != 0 || Header.layer != 0 ||
			Header.polyCount <= 0 || Header.vertCount < 3 ||
			Header.maxLinkCount <= 0 || Header.detailMeshCount != Header.polyCount ||
			Header.detailVertCount < 0 || Header.detailTriCount <= 0 || Header.bvNodeCount < 0 ||
			Header.offMeshConCount != 0 || Header.offMeshBase != Header.polyCount)
			return false;

		const auto AlignedSize = [](size_t Count, size_t ElementSize)
		{ return (Count * ElementSize + 3) & ~size_t(3); };
		const size_t Vertices = AlignedSize(1, sizeof(dtMeshHeader));
		const size_t Polygons = Vertices + AlignedSize(Header.vertCount, 3 * sizeof(float));
		const size_t Links = Polygons + AlignedSize(Header.polyCount, sizeof(dtPoly));
		const size_t Details = Links + AlignedSize(Header.maxLinkCount, sizeof(dtLink));
		const size_t DetailVertices = Details + AlignedSize(Header.detailMeshCount, sizeof(dtPolyDetail));
		const size_t DetailTriangles = DetailVertices + AlignedSize(Header.detailVertCount, 3 * sizeof(float));
		const size_t Tree = DetailTriangles + AlignedSize(Header.detailTriCount, 4);
		const size_t End = Tree + AlignedSize(Header.bvNodeCount, sizeof(dtBVNode));
		if (End != static_cast<size_t>(Data.Num()) ||
			!IsFinite(ToWorldPosition(Header.bmin)) || !IsFinite(ToWorldPosition(Header.bmax)) ||
			Header.bmax[0] <= Header.bmin[0] || Header.bmax[2] <= Header.bmin[2] ||
			!std::isfinite(Header.bvQuantFactor) || Header.bvQuantFactor <= 0.0f)
			return false;

		for (int Index = 0; Index < Header.polyCount; ++Index)
		{
			dtPoly Poly;
			std::memcpy(&Poly, Bytes + Polygons + Index * sizeof(Poly), sizeof(Poly));
			if (Poly.getType() != DT_POLYTYPE_GROUND || Poly.vertCount < 3 || Poly.vertCount > DT_VERTS_PER_POLYGON)
				return false;
			for (int Edge = 0; Edge < Poly.vertCount; ++Edge)
			{
				const unsigned short Neighbor = Poly.neis[Edge];
				if (Poly.verts[Edge] >= Header.vertCount ||
					((Neighbor & DT_EXT_LINK) ? (Neighbor & 0x7fff) > 7 : Neighbor > Header.polyCount))
					return false;
			}

			dtPolyDetail Detail;
			std::memcpy(&Detail, Bytes + Details + Index * sizeof(Detail), sizeof(Detail));
			if (size_t(Detail.vertBase) + Detail.vertCount > size_t(Header.detailVertCount) ||
				size_t(Detail.triBase) + Detail.triCount > size_t(Header.detailTriCount))
				return false;
			for (int Triangle = 0; Triangle < Detail.triCount; ++Triangle)
			{
				const uint8* Corners = Bytes + DetailTriangles + (size_t(Detail.triBase) + Triangle) * 4;
				const int VertexCount = Poly.vertCount + Detail.vertCount;
				if (Corners[0] >= VertexCount || Corners[1] >= VertexCount || Corners[2] >= VertexCount)
					return false;
			}
		}

		for (int Index = 0; Index < Header.bvNodeCount; ++Index)
		{
			dtBVNode Node;
			std::memcpy(&Node, Bytes + Tree + Index * sizeof(Node), sizeof(Node));
			if (Node.i >= Header.polyCount || Node.i < Index - Header.bvNodeCount)
				return false;
		}
		return true;
	}
}

const char* FNavigationBuildSettings::GetValidationError() const
{
	if (!std::isfinite(CellSize) || CellSize <= 0.0f)
		return "Cell size must be finite and greater than zero.";
	if (MaxGridCells <= 0 || MaxGridCells > 4096 * 4096)
		return "Max grid cells must be between 1 and 16777216 (4096 x 4096).";
	return nullptr;
}

const char* FNavAgentProperties::GetValidationError() const
{
	if (!std::isfinite(Height) || Height < CellHeight * 3 || Height >= RC_SPAN_MAX_HEIGHT * CellHeight)
		return "Agent height must be at least 30 cm and within the heightfield range.";
	if (!std::isfinite(Radius) || Radius < 0.0f || Radius > 127 * DefaultCellSize)
		return "Agent radius must be between 0 and 3175 cm.";
	if (!std::isfinite(MaxStepHeight) || MaxStepHeight < 0.0f || MaxStepHeight >= RC_SPAN_MAX_HEIGHT * CellHeight)
		return "Max step height must be non-negative and within the heightfield range.";
	if (!std::isfinite(MaxSlope) || MaxSlope < 0.0f || MaxSlope >= 90.0f)
		return "Max slope must be at least 0 degrees and less than 90 degrees.";
	if (!GetQueryExtent().IsValid())
		return "Query extents must be between 1 and 100000 cm.";
	return nullptr;
}

bool FNavQueryExtent::IsValid() const
{
	constexpr float MaxExtent = 100000.0f;
	return std::isfinite(Horizontal) && std::isfinite(Vertical) &&
		Horizontal >= 1.0f && Vertical >= 1.0f && Horizontal <= MaxExtent && Vertical <= MaxExtent;
}

FRecastNavMesh::FRecastNavMesh() = default;
FRecastNavMesh::~FRecastNavMesh() = default;

void FRecastNavMesh::Reset()
{
	NavMesh.reset();
	TileData.Empty();
}

bool FRecastNavMesh::LoadTile(const unsigned char* Data, int DataSize)
{
	auto* Tile = static_cast<unsigned char*>(dtAlloc(DataSize, DT_ALLOC_PERM));
	if (!Tile)
		return false;

	std::memcpy(Tile, Data, DataSize);
	auto NewMesh = MakeUnique<dtNavMesh>();
	if (dtStatusFailed(NewMesh->init(Tile, DataSize, DT_TILE_FREE_DATA)))
	{
		dtFree(Tile);
		return false;
	}
	NavMesh = std::move(NewMesh);
	return true;
}

bool FRecastNavMesh::CopyFrom(const FRecastNavMesh& Source)
{
	if (this == &Source)
		return true;

	Reset();
	if (!Source.HasData())
		return true;
	if (!LoadTile(Source.TileData.GetData(), Source.TileData.Num()))
		return false;

	TileData = Source.TileData;
	return true;
}

bool FRecastNavMesh::RestoreTileData(TArray<uint8>&& Data)
{
	Reset();
	if (!IsValidSavedTile(Data) || !LoadTile(Data.GetData(), Data.Num()))
		return false;

	TileData = std::move(Data);
	return true;
}

FNavigationBuildResult FRecastNavMesh::Build(const float* Vertices, int VertexCount, const int* Triangles,
	int TriangleCount, const FNavAgentProperties& Agent, bool bBuildHeightDetail, const FNavigationBuildSettings& Settings)
{
	Reset();
	FNavigationBuildResult Result;
	Result.TriangleCount = TriangleCount;
	if (const char* Error = Settings.GetValidationError())
	{
		Result.FailedAt = Error;
		return Result;
	}
	float CellSize = Settings.CellSize;
	if (VertexCount < 3 || TriangleCount < 1)
	{
		Result.FailedAt = "no navigation geometry";
		return Result;
	}
	if (Agent.GetValidationError())
	{
		Result.FailedAt = "invalid agent properties";
		return Result;
	}
	float BoundsMin[3];
	float BoundsMax[3];
	rcCalcBounds(Vertices, VertexCount, BoundsMin, BoundsMax);
	BoundsMax[1] += CellHeight;
	constexpr int MaxGridAxis = 4096;
	const float Width = BoundsMax[0] - BoundsMin[0];
	const float Depth = BoundsMax[2] - BoundsMin[2];
	if (!std::isfinite(Width) || !std::isfinite(Depth) || Width < 0.0f || Depth < 0.0f)
	{
		Result.FailedAt = "invalid navigation bounds";
		return Result;
	}
	if (Settings.bAutoCellSize)
	{
		// 반올림한 실제 격자 수로 검사한다. 긴 맵의 축 제한도 함께 맞춘다.
		auto FitsGrid = [&](float Size)
		{
			const float X = Width / Size;
			const float Z = Depth / Size;
			if (!std::isfinite(X) || !std::isfinite(Z) || X > MaxGridAxis || Z > MaxGridAxis ||
				std::ceil(Agent.Radius / Size) > 127.0f)
				return false;
			const int GridX = std::max(1, static_cast<int>(X + 0.5f));
			const int GridZ = std::max(1, static_cast<int>(Z + 0.5f));
			return GridX * GridZ <= Settings.MaxGridCells;
		};
		if (!FitsGrid(CellSize))
		{
			float Lower = CellSize;
			float Upper = std::max(std::max(CellSize, Width), std::max(Depth, Agent.Radius));
			// Upper는 축당 최대 한 칸이므로 모든 유효한 격자 예산에 들어간다.
			for (int Iteration = 0; Iteration < 64; ++Iteration)
			{
				const float Middle = Lower + (Upper - Lower) * 0.5f;
				if (Middle == Lower || Middle == Upper)
					break;
				if (FitsGrid(Middle))
					Upper = Middle;
				else
					Lower = Middle;
			}
			CellSize = Upper;
		}
	}
	Result.EffectiveCellSize = CellSize;
	// Recast의 거리 필드는 8비트이므로 침식 반경은 127셀 이하여야 한다.
	if (std::ceil(Agent.Radius / CellSize) > 127.0f)
	{
		Result.FailedAt = "agent radius exceeds 127 cells; increase cell size";
		return Result;
	}
	const int WalkableHeight = static_cast<int>(std::ceil(Agent.Height / CellHeight));
	const int WalkableClimb = static_cast<int>(std::floor(Agent.MaxStepHeight / CellHeight));
	const int WalkableRadius = static_cast<int>(std::ceil(Agent.Radius / CellSize));

	const float SizeX = (BoundsMax[0] - BoundsMin[0]) / CellSize;
	const float SizeZ = (BoundsMax[2] - BoundsMin[2]) / CellSize;
	const float Height = (BoundsMax[1] - BoundsMin[1]) / CellHeight;
	if (!std::isfinite(SizeX) || !std::isfinite(SizeZ) || !std::isfinite(Height) ||
		SizeX > MaxGridAxis || SizeZ > MaxGridAxis || Height >= RC_SPAN_MAX_HEIGHT)
	{
		Result.FailedAt = "navigation bounds too large for a single tile";
		return Result;
	}
	rcCalcGridSize(BoundsMin, BoundsMax, CellSize, &Result.GridSizeX, &Result.GridSizeZ);
	if (Settings.bAutoCellSize)
	{
		Result.GridSizeX = std::max(1, Result.GridSizeX);
		Result.GridSizeZ = std::max(1, Result.GridSizeZ);
	}
	const int ColumnCount = Result.GridSizeX * Result.GridSizeZ;
	if (ColumnCount <= 0 || ColumnCount > Settings.MaxGridCells)
	{
		Result.FailedAt = "invalid navigation grid size";
		return Result;
	}

	rcContext Context(false);
	TArray<unsigned char> Areas;
	Areas.SetNum(TriangleCount);
	rcMarkWalkableTriangles(&Context, Agent.MaxSlope, Vertices, VertexCount, Triangles, TriangleCount, Areas.GetData());
	for (const auto Area : Areas)
		Result.WalkableTriangleCount += Area == RC_WALKABLE_AREA;

	rcHeightfield Heightfield;
	if (!rcCreateHeightfield(&Context, Heightfield, Result.GridSizeX, Result.GridSizeZ,
		BoundsMin, BoundsMax, CellSize, CellHeight))
	{
		Result.FailedAt = "rcCreateHeightfield";
		return Result;
	}
	if (!rcRasterizeTriangles(&Context, Vertices, VertexCount, Triangles, Areas.GetData(),
		TriangleCount, Heightfield, WalkableClimb))
	{
		Result.FailedAt = "rcRasterizeTriangles";
		return Result;
	}
	for (int Column = 0; Column < ColumnCount; ++Column)
	{
		for (const rcSpan* Span = Heightfield.spans[Column]; Span; Span = Span->next)
		{
			++Result.SpanCount;
			Result.WalkableSpanCount += Span->area == RC_WALKABLE_AREA;
		}
	}

	rcFilterLedgeSpans(&Context, WalkableHeight, WalkableClimb, Heightfield);
	rcFilterWalkableLowHeightSpans(&Context, WalkableHeight, Heightfield);
	rcCompactHeightfield Compact;
	if (!rcBuildCompactHeightfield(&Context, WalkableHeight, WalkableClimb, Heightfield, Compact))
	{
		Result.FailedAt = "rcBuildCompactHeightfield";
		return Result;
	}
	Result.FilteredWalkableSpanCount = Compact.spanCount;
	if (!rcErodeWalkableArea(&Context, WalkableRadius, Compact))
	{
		Result.FailedAt = "rcErodeWalkableArea";
		return Result;
	}
	for (int Index = 0; Index < Compact.spanCount; ++Index)
		Result.ErodedWalkableSpanCount += Compact.areas[Index] != RC_NULL_AREA;
	if (Result.ErodedWalkableSpanCount == 0)
	{
		Result.FailedAt = "no walkable area";
		return Result;
	}

	// 영역 분할은 Watershed를 쓴다. Monotone은 빠르지만 넓은 맵에서 맵을 가로지르는 길고 가는 다각형(줄무늬)을 만든다.
	// 한 타일을 빌드하므로 타일 가장자리는 0이다. 작은 섬(장식물 윗면 등)은 지우고, 작은 영역은 이웃과 합친다.
	constexpr int MinRegionSide = 8;   // 셀 단위. 이보다 작은 고립 영역은 버린다
	constexpr int MergeRegionSide = 20; // 셀 단위. 이보다 작은 영역은 이웃 영역에 합친다
	if (!rcBuildDistanceField(&Context, Compact))
	{
		Result.FailedAt = "rcBuildDistanceField";
		return Result;
	}
	if (!rcBuildRegions(&Context, Compact, 0, MinRegionSide * MinRegionSide, MergeRegionSide * MergeRegionSide))
	{
		Result.FailedAt = "rcBuildRegions";
		return Result;
	}
	// 윤곽선 한 변의 최대 길이(셀). 0이면 제한이 없어 긴 변이 생기고, 그 변을 공유하는 가는 삼각형이 늘어난다.
	constexpr float MaxEdgeLength = 1200.0f; // cm
	const int MaxEdgeCells = std::max(1, static_cast<int>(MaxEdgeLength / CellSize));
	rcContourSet Contours;
	if (!rcBuildContours(&Context, Compact, 1.3f, MaxEdgeCells, Contours))
	{
		Result.FailedAt = "rcBuildContours";
		return Result;
	}
	Result.ContourCount = Contours.nconts;

	rcPolyMesh Polygons;
	if (!rcBuildPolyMesh(&Context, Contours, DT_VERTS_PER_POLYGON, Polygons) || Polygons.npolys == 0)
	{
		Result.FailedAt = "rcBuildPolyMesh";
		return Result;
	}
	Result.PolygonCount = Polygons.npolys;
	Result.PolygonMeshVertexCount = Polygons.nverts;
	for (int Index = 0; Index < Polygons.npolys; ++Index)
		Polygons.flags[Index] = Polygons.areas[Index] != RC_NULL_AREA ? WalkFlag : 0;

	rcPolyMeshDetail Detail;
	dtNavMeshCreateParams Params{};
	if (bBuildHeightDetail)
	{
		if (!rcBuildPolyMeshDetail(&Context, Polygons, Compact, CellSize * 6.0f, CellHeight, Detail))
		{
			Result.FailedAt = "rcBuildPolyMeshDetail";
			return Result;
		}
		Params.detailMeshes = Detail.meshes;
		Params.detailVerts = Detail.verts;
		Params.detailVertsCount = Detail.nverts;
		Params.detailTris = Detail.tris;
		Params.detailTriCount = Detail.ntris;
	}
	Params.verts = Polygons.verts;
	Params.vertCount = Polygons.nverts;
	Params.polys = Polygons.polys;
	Params.polyAreas = Polygons.areas;
	Params.polyFlags = Polygons.flags;
	Params.polyCount = Polygons.npolys;
	Params.nvp = Polygons.nvp;
	dtVcopy(Params.bmin, Polygons.bmin);
	dtVcopy(Params.bmax, Polygons.bmax);
	Params.cs = Polygons.cs;
	Params.ch = Polygons.ch;
	Params.walkableHeight = Agent.Height;
	Params.walkableClimb = Agent.MaxStepHeight;
	Params.walkableRadius = Agent.Radius;
	Params.buildBvTree = true;

	unsigned char* Data = nullptr;
	int DataSize = 0;
	if (!dtCreateNavMeshData(&Params, &Data, &DataSize))
	{
		Result.FailedAt = "dtCreateNavMeshData";
		return Result;
	}
	const std::unique_ptr<unsigned char, decltype(&dtFree)> ScopedData(Data, dtFree);
	if (!LoadTile(Data, DataSize))
	{
		Result.FailedAt = "dtNavMesh::init";
		return Result;
	}
	// 초기 데이터는 보존하고, Detour가 연결을 작성하는 버퍼는 각 월드가 독립적으로 소유한다.
	TileData.SetNum(DataSize);
	std::memcpy(TileData.GetData(), Data, DataSize);
	return Result;
}

FNavigationPathResult FRecastNavMesh::FindPath(const FVector& WorldStart, const FVector& WorldGoal,
	const FNavQueryExtent& StartExtent, const FNavQueryExtent& GoalExtent, FNavigationDebugData* DebugData) const
{
	if (DebugData)
	{
		DebugData->PathPoints.Reset();
		DebugData->RequestedGoal = WorldGoal;
		DebugData->bHasRequestedGoal = IsFinite(WorldGoal);
		DebugData->bHasProjectedGoal = false;
	}

	FNavigationPathResult Result;
	if (!NavMesh)
		return Result;

	Result.Status = ENavigationQueryResult::Error;
	if (!IsFinite(WorldStart) || !IsFinite(WorldGoal))
	{
		Result.FailedAt = "invalid path endpoints";
		return Result;
	}
	dtNavMeshQuery Query;
	if (dtStatusFailed(Query.init(NavMesh.get(), MaxSearchNodes)))
	{
		Result.FailedAt = "dtNavMeshQuery::init";
		return Result;
	}
	dtQueryFilter Filter;
	Filter.setIncludeFlags(WalkFlag);
	const float Start[] = {WorldStart.X, WorldStart.Z, WorldStart.Y};
	const float Goal[] = {WorldGoal.X, WorldGoal.Z, WorldGoal.Y};
	if (!StartExtent.IsValid() || !GoalExtent.IsValid())
	{
		Result.FailedAt = "invalid query extent";
		return Result;
	}
	// Recast 좌표계는 Y-up이므로 수직 범위가 가운데 축이다.
	const float StartHalfExtents[] = {StartExtent.Horizontal, StartExtent.Vertical, StartExtent.Horizontal};
	const float GoalHalfExtents[] = {GoalExtent.Horizontal, GoalExtent.Vertical, GoalExtent.Horizontal};
	dtPolyRef StartRef = 0;
	dtPolyRef GoalRef = 0;
	float StartOnMesh[3];
	float GoalOnMesh[3];
	const dtStatus StartStatus = Query.findNearestPoly(Start, StartHalfExtents, &Filter, &StartRef, StartOnMesh);
	const dtStatus GoalStatus = Query.findNearestPoly(Goal, GoalHalfExtents, &Filter, &GoalRef, GoalOnMesh);
	if (dtStatusFailed(StartStatus) || dtStatusFailed(GoalStatus))
	{
		Result.FailedAt = "findNearestPoly";
		return Result;
	}
	if (DebugData && GoalRef)
	{
		DebugData->ProjectedGoal = ToWorldPosition(GoalOnMesh);
		DebugData->bHasProjectedGoal = true;
	}
	if (!StartRef || !GoalRef)
	{
		Result.Status = ENavigationQueryResult::NoPath;
		Result.FailedAt = "findNearestPoly (no polygon in range)";
		return Result;
	}

	dtPolyRef Corridor[MaxPathPolygons];
	const dtStatus PathStatus = Query.findPath(StartRef, GoalRef, StartOnMesh, GoalOnMesh, &Filter,
		Corridor, &Result.CorridorPolygonCount, MaxPathPolygons);
	// 탐색 노드가 모자라면(DT_OUT_OF_NODES) Detour는 그때까지 찾은 가장 가까운 지점까지의 경로를 돌려준다.
	// UE(ARecastNavMesh)처럼 이 결과를 버리지 않고 부분 경로로 쓴다. 갈 수 없는 목표에서도 자주 생긴다.
	const bool bOutOfNodes = dtStatusDetail(PathStatus, DT_OUT_OF_NODES);
	if (dtStatusFailed(PathStatus) || dtStatusDetail(PathStatus, DT_BUFFER_TOO_SMALL))
	{
		Result.FailedAt = "findPath (query failed)";
		return Result;
	}
	if (Result.CorridorPolygonCount == 0)
	{
		Result.Status = ENavigationQueryResult::NoPath;
		Result.FailedAt = "findPath (empty corridor)";
		return Result;
	}

	const dtPolyRef LastRef = Corridor[Result.CorridorPolygonCount - 1];
	const bool bPartial = dtStatusDetail(PathStatus, DT_PARTIAL_RESULT) || bOutOfNodes || LastRef != GoalRef;
	float PartialEnd[3];
	if (bPartial && dtStatusFailed(Query.closestPointOnPoly(LastRef, GoalOnMesh, PartialEnd, nullptr)))
	{
		Result.FailedAt = "closestPointOnPoly (partial path endpoint)";
		return Result;
	}

	float Points[MaxPathPolygons * 3];
	int PointCount = 0;
	const dtStatus StraightStatus = Query.findStraightPath(StartOnMesh, bPartial ? PartialEnd : GoalOnMesh, Corridor,
		Result.CorridorPolygonCount, Points, nullptr, nullptr, &PointCount, MaxPathPolygons);
	if (dtStatusFailed(StraightStatus) || dtStatusDetail(StraightStatus, DT_PARTIAL_RESULT | DT_BUFFER_TOO_SMALL) ||
		PointCount == 0)
	{
		Result.FailedAt = "findStraightPath (could not extract waypoints)";
		return Result;
	}
	if (bPartial && PointCount < 2)
	{
		Result.Status = ENavigationQueryResult::NoPath;
		Result.FailedAt = "findStraightPath (no movement on partial path)";
		return Result;
	}
	Result.PathPoints.Reserve(PointCount);
	for (int Index = 0; Index < PointCount; ++Index)
		Result.PathPoints.Add(ToWorldPosition(&Points[Index * 3]));
	if (DebugData)
		DebugData->PathPoints = Result.PathPoints;
	Result.Status = bPartial ? ENavigationQueryResult::PartialPath : ENavigationQueryResult::Success;
	return Result;
}

bool FRecastNavMesh::ProjectPoint(const FVector& WorldPoint, const FNavQueryExtent& Extent, FVector& OutProjected) const
{
	if (!NavMesh || !IsFinite(WorldPoint) || !Extent.IsValid())
		return false;

	dtNavMeshQuery Query;
	if (dtStatusFailed(Query.init(NavMesh.get(), MaxSearchNodes)))
		return false;

	dtQueryFilter Filter;
	Filter.setIncludeFlags(WalkFlag);
	const float Point[] = {WorldPoint.X, WorldPoint.Z, WorldPoint.Y};
	const float HalfExtents[] = {Extent.Horizontal, Extent.Vertical, Extent.Horizontal};
	dtPolyRef PolyRef = 0;
	float NearestPoint[3];
	const dtStatus Status = Query.findNearestPoly(Point, HalfExtents, &Filter, &PolyRef, NearestPoint);
	if (dtStatusFailed(Status) || !PolyRef)
		return false;

	OutProjected = ToWorldPosition(NearestPoint);
	return true;
}

bool FRecastNavMesh::GatherDebugGeometry(FNavigationDebugData& DebugData) const
{
	DebugData.SurfaceTriangles.Reset();
	DebugData.BoundarySegments.Reset();
	const dtNavMesh* Mesh = NavMesh.get();
	if (!Mesh)
		return false;
	const dtMeshTile* Tile = Mesh->getTile(0);
	if (!Tile || !Tile->header)
		return false;

	dtNavMeshQuery Query;
	if (dtStatusFailed(Query.init(Mesh, MaxSearchNodes)))
		return false;
	dtQueryFilter Filter;
	Filter.setIncludeFlags(WalkFlag);
	const dtPolyRef RefBase = Mesh->getPolyRefBase(Tile);
	for (int Index = 0; Index < Tile->header->polyCount; ++Index)
	{
		const dtPoly& Polygon = Tile->polys[Index];
		if (Polygon.getType() != DT_POLYTYPE_GROUND || (Polygon.flags & WalkFlag) == 0)
			continue;
		const dtPolyDetail& Detail = Tile->detailMeshes[Index];
		for (int TriangleIndex = 0; TriangleIndex < Detail.triCount; ++TriangleIndex)
		{
			const unsigned char* Triangle = &Tile->detailTris[(Detail.triBase + TriangleIndex) * 4];
			FVector WorldVertices[3];
			for (int Corner = 0; Corner < 3; ++Corner)
			{
				const int Vertex = Triangle[Corner];
				const float* Position = Vertex < Polygon.vertCount
					? &Tile->verts[Polygon.verts[Vertex] * 3]
					: &Tile->detailVerts[(Detail.vertBase + Vertex - Polygon.vertCount) * 3];
				WorldVertices[Corner] = ToWorldPosition(Position);
			}
			DebugData.SurfaceTriangles.Add(FNavigationDebugTriangle{WorldVertices[0], WorldVertices[2], WorldVertices[1]});
		}

		float Segments[DT_VERTS_PER_POLYGON * 6];
		int SegmentCount = 0;
		const dtStatus Status = Query.getPolyWallSegments(RefBase | Index, &Filter,
			Segments, nullptr, &SegmentCount, DT_VERTS_PER_POLYGON);
		if (dtStatusFailed(Status) || dtStatusDetail(Status, DT_BUFFER_TOO_SMALL))
			return false;
		for (int SegmentIndex = 0; SegmentIndex < SegmentCount; ++SegmentIndex)
		{
			const float* Segment = &Segments[SegmentIndex * 6];
			DebugData.BoundarySegments.Add(FNavigationDebugSegment{ToWorldPosition(Segment), ToWorldPosition(Segment + 3)});
		}
	}
	return true;
}
