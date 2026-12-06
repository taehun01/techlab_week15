#pragma once

#include "UObject/Object.h"
#include "Navigation/NavigationDebugData.h"
#include "Navigation/NavigationTypes.h"
#include "NavigationSystem.generated.h"

class FRecastNavMesh;
class UWorld;

// 월드 하나의 내비게이션 메시와 경로 질의를 관리한다.
// 에이전트 종류(반경·높이 등)마다 내비메시를 하나씩 갖는다 (UE SupportedAgents).
// 인덱스 0이 기본 에이전트이며, 에이전트를 지정하지 않은 질의는 기본 에이전트를 쓴다.
UCLASS()
class UNavigationSystemV1 : public UObject
{
	GENERATED_BODY()

public:
	UNavigationSystemV1();
	virtual ~UNavigationSystemV1() override;

	static UNavigationSystemV1* GetCurrent(UWorld* World);

	// 지원 에이전트마다 내비메시를 굽는다. 하나라도 실패하면 모두 비우고 실패 결과를 돌려준다.
	FNavigationBuildResult Build(const TArray<FNavAgentProperties>& Agents, const FNavigationBuildSettings& Settings = {});
	FNavigationBuildResult Build(const FNavAgentProperties& Agent = {}, const FNavigationBuildSettings& Settings = {});

	// 기본 에이전트 내비메시로 질의한다.
	FNavigationPathResult FindPathToLocationSynchronously(const FVector& Start, const FVector& Goal);
	// 질의 에이전트의 반경·높이에 가장 잘 맞는 내비메시로 질의한다.
	// 출발점은 고른 에이전트의 기본 범위로 붙이고, 목표점은 GoalExtent가 있으면 그 범위로 붙인다.
	FNavigationPathResult FindPathToLocationSynchronously(const FVector& Start, const FVector& Goal,
		const FNavAgentProperties& QueryAgent, const FNavQueryExtent* GoalExtent = nullptr);

	bool ProjectPointToNavigation(const FVector& Point, FVector& OutProjected,
		const FNavQueryExtent* Extent = nullptr) const;
	bool ProjectPointToNavigation(const FVector& Point, const FNavAgentProperties& QueryAgent,
		FVector& OutProjected, const FNavQueryExtent* Extent = nullptr) const;

	// 반경·높이가 질의 에이전트를 모두 덮는 것 중 가장 작은 에이전트, 없으면 가장 가까운 에이전트. 없으면 -1.
	int32 FindBestAgentIndex(const FNavAgentProperties& QueryAgent) const;
	int32 GetAgentCount() const { return Entries.Num(); }
	const FNavAgentProperties* GetAgent(int32 Index) const;

	bool IsNavigationBuilt() const;
	bool IsNavigationBuilt(int32 AgentIndex) const;

	// 디버그 표시는 한 번에 한 에이전트의 내비메시만 그린다. 경로 질의는 사용한 에이전트로 자동 전환한다.
	const FNavigationDebugData& GetDebugData() const { return DebugData; }
	int32 GetDebugAgentIndex() const { return DebugAgentIndex; }
	void SetDebugAgentIndex(int32 Index);

	// 기본 에이전트 타일 (예전 단일 내비메시 API와 호환).
	const TArray<uint8>& GetBuiltTileData() const;
	const TArray<uint8>& GetBuiltTileData(int32 AgentIndex) const;
	bool RestoreBuiltTileData(TArray<uint8>&& Data);
	// 저장된 에이전트별 타일을 되살린다. 하나라도 실패하면 모두 비운다.
	bool RestoreBuiltTileData(const TArray<FNavAgentProperties>& Agents, TArray<TArray<uint8>>&& Tiles);

	void Clear();
	bool CopyBuiltDataFrom(const UNavigationSystemV1& Source);

private:
	struct FAgentNavMesh
	{
		FAgentNavMesh();
		~FAgentNavMesh();
		FAgentNavMesh(FAgentNavMesh&&) noexcept;
		FAgentNavMesh& operator=(FAgentNavMesh&&) noexcept;

		FNavAgentProperties Agent;
		TUniquePtr<FRecastNavMesh> NavMesh;
		TArray<FNavigationDebugTriangle> SurfaceTriangles;
		TArray<FNavigationDebugSegment> BoundarySegments;
	};

	bool AddEntry(const FNavAgentProperties& Agent, TArray<uint8>&& Data);
	void GatherEntryDebugGeometry(FAgentNavMesh& Entry);

	TArray<FAgentNavMesh> Entries;
	FNavigationDebugData DebugData;
	int32 DebugAgentIndex = 0;
};
