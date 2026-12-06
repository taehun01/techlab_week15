#include "EnginePCH.h"
#include "Navigation/NavigationSystem.h"
#include "Navigation/RecastNavMesh.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Landscape/LandscapeProxy.h"

#include <cmath>
#include <limits>

namespace
{
	template <typename FGetWorldVertex>
	bool AppendGeometry(int32 VertexCount, const TArray<uint32>& Indices, bool bFlipWinding,
		FGetWorldVertex GetWorldVertex, TArray<float>& Vertices, TArray<int>& Triangles)
	{
		constexpr int32 MaxArraySize = std::numeric_limits<int32>::max();
		if (VertexCount <= 0 || Indices.IsEmpty() || Indices.Num() % 3 != 0 ||
			VertexCount > (MaxArraySize - Vertices.Num()) / 3 ||
			Indices.Num() > MaxArraySize - Triangles.Num())
			return false;

		for (const uint32 Index : Indices)
			if (Index >= static_cast<uint32>(VertexCount))
				return false;

		const int OldFloatCount = Vertices.Num();
		const int BaseVertex = OldFloatCount / 3;
		for (int32 Index = 0; Index < VertexCount; ++Index)
		{
			const FVector Position = GetWorldVertex(Index);
			if (!std::isfinite(Position.X) || !std::isfinite(Position.Y) || !std::isfinite(Position.Z))
			{
				Vertices.SetNum(OldFloatCount);
				return false;
			}
			Vertices.Add(Position.X);
			Vertices.Add(Position.Z);
			Vertices.Add(Position.Y);
		}
		for (int32 Index = 0; Index < Indices.Num(); Index += 3)
		{
			Triangles.Add(BaseVertex + static_cast<int>(Indices[Index]));
			Triangles.Add(BaseVertex + static_cast<int>(Indices[Index + (bFlipWinding ? 2 : 1)]));
			Triangles.Add(BaseVertex + static_cast<int>(Indices[Index + (bFlipWinding ? 1 : 2)]));
		}
		return true;
	}

	bool AppendStaticMesh(const UStaticMeshComponent& Component, TArray<float>& Vertices, TArray<int>& Triangles)
	{
		const FStaticMeshData* Mesh = Component.GetMeshData();
		if (!Mesh)
			return false;

		const FMatrix World = Component.GetWorldMatrix();
		const float Determinant = World.Determinant();
		if (!std::isfinite(Determinant) || Determinant == 0.0f)
			return false;

		// Y/Z 교환은 면을 뒤집는다. 월드 변환에 미러가 있으면 두 반전이 상쇄된다.
		return AppendGeometry(Mesh->Vertices.Num(), Mesh->Indices, Determinant > 0.0f,
			[&](int32 Index) { return World.TransformPosition(Mesh->Vertices[Index].Position); },
			Vertices, Triangles);
	}

	bool AppendLandscape(const ALandscapeProxy& Actor, TArray<float>& Vertices, TArray<int>& Triangles)
	{
		FLandscapeNavigationGeometry Geometry;
		const USceneComponent* Root = Actor.GetRootComponent();
		if (!Root || !LandscapeDataAccess::ExportNavigationGeometry(Actor.GetHeightfieldData(), Root->GetWorldMatrix(), Geometry))
			return false;

		// 지형 내보내기는 방향을 보존하는 변환만 지원하므로 Y/Z 교환 후 인덱스를 뒤집는다.
		return AppendGeometry(Geometry.WorldVertices.Num(), Geometry.Indices, true,
			[&](int32 Index) { return Geometry.WorldVertices[Index]; }, Vertices, Triangles);
	}

	bool Covers(const FNavAgentProperties& Nav, const FNavAgentProperties& Query)
	{
		return Nav.Radius >= Query.Radius && Nav.Height >= Query.Height;
	}

	float AgentDistance(const FNavAgentProperties& A, const FNavAgentProperties& B)
	{
		const float DR = A.Radius - B.Radius;
		const float DH = A.Height - B.Height;
		return DR * DR + DH * DH;
	}
}

UNavigationSystemV1::FAgentNavMesh::FAgentNavMesh()
	: NavMesh(MakeUnique<FRecastNavMesh>())
{
}

UNavigationSystemV1::FAgentNavMesh::~FAgentNavMesh() = default;
UNavigationSystemV1::FAgentNavMesh::FAgentNavMesh(FAgentNavMesh&&) noexcept = default;
UNavigationSystemV1::FAgentNavMesh& UNavigationSystemV1::FAgentNavMesh::operator=(FAgentNavMesh&&) noexcept = default;

UNavigationSystemV1::UNavigationSystemV1() = default;
UNavigationSystemV1::~UNavigationSystemV1() = default;

UNavigationSystemV1* UNavigationSystemV1::GetCurrent(UWorld* World)
{
	return World ? World->GetNavigationSystem() : nullptr;
}

FNavigationBuildResult UNavigationSystemV1::Build(const FNavAgentProperties& Agent, const FNavigationBuildSettings& Settings)
{
	TArray<FNavAgentProperties> Agents;
	Agents.Add(Agent);
	return Build(Agents, Settings);
}

FNavigationBuildResult UNavigationSystemV1::Build(const TArray<FNavAgentProperties>& Agents, const FNavigationBuildSettings& Settings)
{
	Clear();
	FNavigationBuildResult Result;
	if (const char* Error = Settings.GetValidationError())
	{
		Result.FailedAt = Error;
		return Result;
	}
	const auto* World = Cast<UWorld>(GetOuter());
	if (!World)
	{
		Result.FailedAt = "no navigation world";
		return Result;
	}
	if (Agents.IsEmpty())
	{
		Result.FailedAt = "no navigation agents";
		return Result;
	}
	TArray<float> Vertices;
	TArray<int> Triangles;
	for (const ULevel* Level : World->GetLevels())
	{
		if (!Level)
			continue;
		for (const AActor* Actor : Level->GetActors())
		{
			if (!Actor || !Actor->GetActorEnableCollision() || Cast<APawn>(Actor) || World->IsPendingDestroy(Actor))
				continue;
			// 렌더 청크의 현재 LOD와 관계없이 액터의 전체 원본 격자를 한 번만 수집한다.
			if (const auto* Landscape = Cast<ALandscapeProxy>(Actor); Landscape && Landscape->GetHeightfieldData().IsValid())
			{
				if (!AppendLandscape(*Landscape, Vertices, Triangles))
				{
					KRS_LOG(Warning, "[NavMesh] Could not export LOD 0 geometry for landscape '{}'.", Landscape->GetName());
					Result.FailedAt = "landscape LOD 0 geometry";
					Result.TriangleCount = Triangles.Num() / 3;
					return Result;
				}
				++Result.LandscapeCount;
			}
			for (const auto* Component : Actor->GetComponents())
			{
				const auto* Mesh = Cast<UStaticMeshComponent>(Component);
				if (Mesh && Mesh->IsRegistered() && Mesh->CanEverAffectNavigation() &&
					!Mesh->IsEditorIcon() && !Mesh->IsSimulatingPhysics() && AppendStaticMesh(*Mesh, Vertices, Triangles))
					++Result.MeshComponentCount;
			}
		}
	}

	// 입력 지오메트리는 한 번만 모으고 에이전트마다 따로 굽는다.
	// 돌려주는 통계는 기본 에이전트(0번)의 것이며, 실패하면 실패한 에이전트의 것이다.
	FNavigationBuildResult FirstResult;
	for (int32 Index = 0; Index < Agents.Num(); ++Index)
	{
		FAgentNavMesh Entry;
		Entry.Agent = Agents[Index];
		FNavigationBuildResult MeshResult = Entry.NavMesh->Build(Vertices.GetData(), Vertices.Num() / 3,
			Triangles.GetData(), Triangles.Num() / 3, Entry.Agent, true, Settings);
		MeshResult.MeshComponentCount = Result.MeshComponentCount;
		MeshResult.LandscapeCount = Result.LandscapeCount;
		if (MeshResult.FailedAt)
		{
			KRS_LOG(Warning, "[NavMesh] Agent {} (radius {}, height {}) build failed: {}",
				Index, Entry.Agent.Radius, Entry.Agent.Height, MeshResult.FailedAt);
			Clear();
			return MeshResult;
		}
		GatherEntryDebugGeometry(Entry);
		Entries.Add(std::move(Entry));
		if (Index == 0)
			FirstResult = MeshResult;
	}
	SetDebugAgentIndex(0);
	return FirstResult;
}

int32 UNavigationSystemV1::FindBestAgentIndex(const FNavAgentProperties& QueryAgent) const
{
	int32 BestCovering = -1;
	int32 BestNearest = -1;
	for (int32 Index = 0; Index < Entries.Num(); ++Index)
	{
		const FNavAgentProperties& Agent = Entries[Index].Agent;
		const float Distance = AgentDistance(Agent, QueryAgent);
		if (Covers(Agent, QueryAgent) &&
			(BestCovering < 0 || Distance < AgentDistance(Entries[BestCovering].Agent, QueryAgent)))
			BestCovering = Index;
		if (BestNearest < 0 || Distance < AgentDistance(Entries[BestNearest].Agent, QueryAgent))
			BestNearest = Index;
	}
	return BestCovering >= 0 ? BestCovering : BestNearest;
}

const FNavAgentProperties* UNavigationSystemV1::GetAgent(int32 Index) const
{
	return Index >= 0 && Index < Entries.Num() ? &Entries[Index].Agent : nullptr;
}

FNavigationPathResult UNavigationSystemV1::FindPathToLocationSynchronously(const FVector& Start, const FVector& Goal)
{
	if (Entries.IsEmpty())
		return {};
	SetDebugAgentIndex(0);
	const FNavQueryExtent Extent = Entries[0].Agent.GetQueryExtent();
	return Entries[0].NavMesh->FindPath(Start, Goal, Extent, Extent, &DebugData);
}

FNavigationPathResult UNavigationSystemV1::FindPathToLocationSynchronously(const FVector& Start, const FVector& Goal,
	const FNavAgentProperties& QueryAgent, const FNavQueryExtent* GoalExtent)
{
	const int32 Index = FindBestAgentIndex(QueryAgent);
	if (Index < 0)
		return {};
	SetDebugAgentIndex(Index);
	const FNavQueryExtent StartExtent = Entries[Index].Agent.GetQueryExtent();
	return Entries[Index].NavMesh->FindPath(Start, Goal, StartExtent, GoalExtent ? *GoalExtent : StartExtent, &DebugData);
}

bool UNavigationSystemV1::ProjectPointToNavigation(const FVector& Point, FVector& OutProjected,
	const FNavQueryExtent* Extent) const
{
	if (Entries.IsEmpty() || !Entries[0].NavMesh)
		return false;
	const FNavQueryExtent DefaultExtent = Entries[0].Agent.GetQueryExtent();
	return Entries[0].NavMesh->ProjectPoint(Point, Extent ? *Extent : DefaultExtent, OutProjected);
}

bool UNavigationSystemV1::ProjectPointToNavigation(const FVector& Point, const FNavAgentProperties& QueryAgent,
	FVector& OutProjected, const FNavQueryExtent* Extent) const
{
	const int32 Index = FindBestAgentIndex(QueryAgent);
	if (Index < 0 || !Entries[Index].NavMesh)
		return false;
	const FNavQueryExtent DefaultExtent = Entries[Index].Agent.GetQueryExtent();
	return Entries[Index].NavMesh->ProjectPoint(Point, Extent ? *Extent : DefaultExtent, OutProjected);
}

bool UNavigationSystemV1::IsNavigationBuilt() const
{
	return IsNavigationBuilt(0);
}

bool UNavigationSystemV1::IsNavigationBuilt(int32 AgentIndex) const
{
	return AgentIndex >= 0 && AgentIndex < Entries.Num() && Entries[AgentIndex].NavMesh->HasData();
}

void UNavigationSystemV1::SetDebugAgentIndex(int32 Index)
{
	if (Index < 0 || Index >= Entries.Num())
	{
		DebugAgentIndex = 0;
		DebugData = {};
		return;
	}
	if (Index == DebugAgentIndex && !DebugData.SurfaceTriangles.IsEmpty())
		return;

	// 에이전트를 바꾸면 이전 에이전트의 경로 표시는 의미가 없으므로 함께 비운다.
	DebugAgentIndex = Index;
	DebugData = {};
	DebugData.SurfaceTriangles = Entries[Index].SurfaceTriangles;
	DebugData.BoundarySegments = Entries[Index].BoundarySegments;
}

const TArray<uint8>& UNavigationSystemV1::GetBuiltTileData() const
{
	return GetBuiltTileData(0);
}

const TArray<uint8>& UNavigationSystemV1::GetBuiltTileData(int32 AgentIndex) const
{
	static const TArray<uint8> EmptyTile{};
	return AgentIndex >= 0 && AgentIndex < Entries.Num() ? Entries[AgentIndex].NavMesh->GetTileData() : EmptyTile;
}

bool UNavigationSystemV1::RestoreBuiltTileData(TArray<uint8>&& Data)
{
	// 에이전트 정보가 없는 예전 데이터는 기본 에이전트 값으로 되살린다.
	TArray<FNavAgentProperties> Agents;
	Agents.Add(FNavAgentProperties{});
	TArray<TArray<uint8>> Tiles;
	Tiles.Add(std::move(Data));
	return RestoreBuiltTileData(Agents, std::move(Tiles));
}

bool UNavigationSystemV1::RestoreBuiltTileData(const TArray<FNavAgentProperties>& Agents, TArray<TArray<uint8>>&& Tiles)
{
	Clear();
	if (Agents.IsEmpty() || Agents.Num() != Tiles.Num())
		return false;
	for (int32 Index = 0; Index < Agents.Num(); ++Index)
	{
		if (!AddEntry(Agents[Index], std::move(Tiles[Index])))
		{
			Clear();
			return false;
		}
	}
	SetDebugAgentIndex(0);
	return true;
}

bool UNavigationSystemV1::AddEntry(const FNavAgentProperties& Agent, TArray<uint8>&& Data)
{
	if (Agent.GetValidationError())
		return false;
	FAgentNavMesh Entry;
	Entry.Agent = Agent;
	if (!Entry.NavMesh->RestoreTileData(std::move(Data)))
		return false;
	GatherEntryDebugGeometry(Entry);
	Entries.Add(std::move(Entry));
	return true;
}

void UNavigationSystemV1::GatherEntryDebugGeometry(FAgentNavMesh& Entry)
{
	FNavigationDebugData Gathered;
	if (!Entry.NavMesh->GatherDebugGeometry(Gathered))
	{
		KRS_LOG(Warning, "[NavMesh] Could not build navigation debug geometry.");
		return;
	}
	Entry.SurfaceTriangles = std::move(Gathered.SurfaceTriangles);
	Entry.BoundarySegments = std::move(Gathered.BoundarySegments);
}

void UNavigationSystemV1::Clear()
{
	Entries.Empty();
	DebugData = {};
	DebugAgentIndex = 0;
}

bool UNavigationSystemV1::CopyBuiltDataFrom(const UNavigationSystemV1& Source)
{
	Clear();
	for (const FAgentNavMesh& SourceEntry : Source.Entries)
	{
		FAgentNavMesh Entry;
		Entry.Agent = SourceEntry.Agent;
		if (!Entry.NavMesh->CopyFrom(*SourceEntry.NavMesh))
		{
			Clear();
			return false;
		}
		Entry.SurfaceTriangles = SourceEntry.SurfaceTriangles;
		Entry.BoundarySegments = SourceEntry.BoundarySegments;
		Entries.Add(std::move(Entry));
	}
	SetDebugAgentIndex(Source.DebugAgentIndex);
	return true;
}
