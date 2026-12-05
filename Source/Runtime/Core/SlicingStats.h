#pragma once

#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/Types.h"

enum class ESlicingEventKind : uint8
{
	None,
	Capture,
	Placement
};

enum class ESlicingTargetMode : uint8
{
	FirstDecompose,
	InitialCacheReuse,
	RemnantRecut
};

struct FSlicingTargetRecord
{
	FString TargetName;
	ESlicingTargetMode Mode = ESlicingTargetMode::InitialCacheReuse;
	int32 InputTriangles = 0;
	int32 CellsBefore = 0;
	int32 CellsAfter = 0;
	int32 IntersectionCells = 0;
	double DecomposeMs = 0.0;
	double CellCutMs = 0.0;
	double BoundaryBuildMs = 0.0;
	double BufferPrepMs = 0.0;
	double PhysicsCookRegMs = 0.0;
};

struct FSlicingFrameRecord
{
	bool bValid = false;
	uint64 FrameId = 0;
	double FrameMs = 0.0;
	bool bFrameCompleted = false;
	bool bBudgetExceeded = false;
};

struct FSlicingEventRecord
{
	static constexpr double FrameBudgetMs = 16.7;

	uint64 EventId = 0;
	ESlicingEventKind Kind = ESlicingEventKind::None;
	bool bSucceeded = true;
	FString FailureSummary;

	FSlicingFrameRecord CaptureCallbackFrame;
	FSlicingFrameRecord ApplyFrame;

	double EventStartSeconds = 0.0;
	double EventElapsedMs = 0.0;

	double TotalDecomposeMs = 0.0;
	double TotalCellCutMs = 0.0;
	double TotalBoundaryBuildMs = 0.0;
	double TotalBufferPrepMs = 0.0;
	double TotalPhysicsCookRegMs = 0.0;

	double SpawnedBufferPrepMs = 0.0;
	double SpawnedPhysicsCookRegMs = 0.0;

	TArray<FSlicingTargetRecord> Targets;
};

// Stores the most recent photo capture / placement slicing breakdown for `stat slicing`
// and updates per-frame budget completion when each engine frame ends.
class FSlicingStats
{
public:
	static void BeginFrame();
	static void EndFrame(double ActualFrameMs);
	static uint64 GetCurrentFrameId();

	static uint64 AllocateEventId();
	static void RecordEvent(FSlicingEventRecord Event);
	static void SetPendingCaptureEvent(FSlicingEventRecord Event);
	static bool ConsumePendingCaptureEvent(FSlicingEventRecord& OutEvent);
	static const FSlicingEventRecord& GetLastEvent();
	static void Reset();

	static const char* EventKindToString(ESlicingEventKind Kind);
	static const char* TargetModeToString(ESlicingTargetMode Mode);
};
