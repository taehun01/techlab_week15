#include "EnginePCH.h"
#include "NavigationDebug.h"
#include "Math/Vector.h"
#include "Engine/World.h"
#include "Render/LineBatcher.h"
#include "Render/TriangleBatcher.h"
#include "Navigation/NavigationSystem.h"


void FNavigationDebug::DrawNavMeshSurface(UWorld* World, FTriangleBatcher* TriangleBatcher)
{
	const auto* NavigationSystem = UNavigationSystemV1::GetCurrent(World);

	if (!NavigationSystem)
		return;

	if (!TriangleBatcher)
		return;

	const FVector4 MeshColor(0.0f, 0.7f, 0.0f, 0.2f);
	const FVector Offset(0.0f, 0.0f, 10.0f);

	auto& DebugData = NavigationSystem->GetDebugData();
	auto& Triangles = DebugData.SurfaceTriangles;

	// 각 삼각형 메시 그리기
	for (const auto& Triangle : Triangles)
	{
		FVector A = Triangle.A + Offset;
		FVector B = Triangle.B + Offset;
		FVector C = Triangle.C + Offset;
		TriangleBatcher->AddTriangle(A, B, C, MeshColor);
	}
}

void FNavigationDebug::DrawNavMeshLines(UWorld* World, FLineBatcher* LineBatcher)
{
	const auto* NavigationSystem = UNavigationSystemV1::GetCurrent(World);

	if (!NavigationSystem)
		return;

	if (!LineBatcher)
		return;

	auto& DebugData = NavigationSystem->GetDebugData();
	auto& BoundarySegments = DebugData.BoundarySegments;

	// 1. Build된 NavMesh 데이터 그리기
	FVector Padding = FVector(0.0f, 0.0f, 10.0f);
	FVector4 MeshColor = FVector4(0.0f, 0.9f, 0.0f, 1.0f);
	FVector4 BoundaryColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);

	// 내부 메시 그리기
	for (auto& Triangle : DebugData.SurfaceTriangles)
	{
		TArray<FVector> Items;

		Items.Push(Triangle.A + Padding);
		Items.Push(Triangle.B + Padding);
		Items.Push(Triangle.C + Padding);
		Items.Push(Triangle.A + Padding);

		LineBatcher->AddPath(Items, MeshColor);
	}

	// 메시의 외곽선 그리기
	for (auto& Segment : DebugData.BoundarySegments)
	{
		LineBatcher->AddLine(
		    Segment.Start + Padding,
		    Segment.End + Padding,
		    BoundaryColor
		);
	}

	// 2. 계산된 Destination까지의 Path 그리기

	FVector4 PathColor = FVector4(1.0f, 0.0f, 0.0f, 1.0f);
	FVector4 RequestedColor = FVector4(0.0f, 0.0f, 0.0f, 1.0f);
	FVector4 ProjectedColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);

	// 계산된 도착점
	if (DebugData.bHasProjectedGoal)
	{
		LineBatcher->AddSphere(DebugData.ProjectedGoal, 36.0f, ProjectedColor, 32);
	}

	// 요청된 도착점
	if (DebugData.bHasRequestedGoal)
	{
		LineBatcher->AddSphere(DebugData.RequestedGoal, 36.0f, RequestedColor, 32);
	}

	LineBatcher->AddPath(DebugData.PathPoints, PathColor);
};