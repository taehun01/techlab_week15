#pragma once

#include "Containers/Array.h"
#include "Math/Vector.h"

// 점을 내비메시에 붙일 때 찾는 범위의 반 크기(cm). 이 범위 안의 가장 가까운 내비메시 지점으로 옮긴다.
struct FNavQueryExtent
{
	float Horizontal = 75.0f; // XY 평면 반경
	float Vertical = 100.0f;  // 위아래 범위

	bool IsValid() const;
};

struct FNavAgentProperties
{
	// 월드 단위는 cm이며 경사는 각도(도)다.
	float Radius = 50.0f;
	float Height = 180.0f;
	float MaxStepHeight = 30.0f;
	float MaxSlope = 45.0f;
	// 경로 질의 기본 범위 (UE DefaultQueryExtent). 굽기에는 쓰지 않으므로 바꿔도 다시 굽지 않아도 된다.
	float QueryExtentHorizontal = 75.0f;
	float QueryExtentVertical = 100.0f;

	FNavQueryExtent GetQueryExtent() const { return {QueryExtentHorizontal, QueryExtentVertical}; }
	const char* GetValidationError() const;
};

// 모든 에이전트가 공유하는 단일 타일 빌드 설정.
struct FNavigationBuildSettings
{
	float CellSize = 25.0f;
	int MaxGridCells = 4 * 1024 * 1024;
	// 기준 셀 크기는 유지하고, 격자 한도를 넘으면 빌드마다 필요한 만큼만 키운다.
	bool bAutoCellSize = false;

	const char* GetValidationError() const;
};

struct FNavigationBuildResult
{
	int MeshComponentCount = 0;
	int LandscapeCount = 0;
	int WalkableTriangleCount = 0;
	int TriangleCount = 0;
	int GridSizeX = 0;
	int GridSizeZ = 0;
	float EffectiveCellSize = 0.0f;
	int WalkableSpanCount = 0;
	int SpanCount = 0;
	int FilteredWalkableSpanCount = 0;
	int ErodedWalkableSpanCount = 0;
	int ContourCount = 0;
	int PolygonCount = 0;
	int PolygonMeshVertexCount = 0;
	const char* FailedAt = nullptr;
};

enum class ENavigationQueryResult : uint8
{
	Success,
	NoNavigationData,
	NoPath,
	Error,
	PartialPath,
};

struct FNavigationPathResult
{
	ENavigationQueryResult Status = ENavigationQueryResult::NoNavigationData;
	TArray<FVector> PathPoints; // Kurisu 월드 좌표. 완전 경로와 부분 경로의 이동 지점.
	int CorridorPolygonCount = 0;
	const char* FailedAt = nullptr;
};
