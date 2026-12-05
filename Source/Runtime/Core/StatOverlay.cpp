#include "EnginePCH.h"
#include "StatOverlay.h"
#include "Core/Console/ConsoleManager.h"
#include "Core/SlicingStats.h"

#include "EngineStatics.h"

#include <cctype>
#include <format>
#include <psapi.h>

#pragma comment(lib, "psapi")

namespace
{
	// 콘솔 입력은 대소문자를 구분하지 않는다. UE도 "STAT FPS"와 "stat fps"를 같게 다룬다.
	bool EqualsIgnoreCase(const FString& A, const char* B)
	{
		uint64 Index = 0;
		for (; Index < A.size() && B[Index] != '\0'; ++Index)
		{
			const int Left = std::tolower(static_cast<unsigned char>(A[Index]));
			const int Right = std::tolower(static_cast<unsigned char>(B[Index]));
			if (Left != Right)
				return false;
		}
		return Index == A.size() && B[Index] == '\0';
	}

	// 공백 구분 토큰으로 나눈다. 연속 공백과 앞뒤 공백은 무시한다.
	void Tokenize(const FString& Line, TArray<FString>& OutTokens)
	{
		OutTokens.Reset();
		uint64 Cursor = 0;
		while (Cursor < Line.size())
		{
			while (Cursor < Line.size() && std::isspace(static_cast<unsigned char>(Line[Cursor])))
				++Cursor;
			const uint64 Start = Cursor;
			while (Cursor < Line.size() && !std::isspace(static_cast<unsigned char>(Line[Cursor])))
				++Cursor;
			if (Cursor > Start)
				OutTokens.Add(Line.substr(Start, Cursor - Start));
		}
	}
}

// 샘플 구간이 찰 때만 표시 수치를 바꿔 숫자가 매 프레임 튀지 않게 한다.
void FStatOverlay::Tick(const float DeltaTime)
{
	AccumulatedTime += DeltaTime;
	++AccumulatedFrames;

	if (AccumulatedTime < SampleInterval || AccumulatedFrames <= 0)
		return;

	DisplayFPS = static_cast<float>(AccumulatedFrames) / AccumulatedTime;
	DisplayFrameTimeMs = (AccumulatedTime / static_cast<float>(AccumulatedFrames)) * 1000.0f;

	AccumulatedTime = 0.0f;
	AccumulatedFrames = 0;
}

// stat 명령만 소비하고 나머지는 호출자에게 되돌린다.
bool FStatOverlay::ExecCommand(const FString& CommandLine, FString& OutMessage)
{
	TArray<FString> Tokens;
	Tokenize(CommandLine, Tokens);

	if (Tokens.Num() == 0 || !EqualsIgnoreCase(Tokens[0], "stat"))
		return false;

	if (Tokens.Num() < 2)
	{
		OutMessage = "Usage: stat <fps|memory|profile|light|decal|skinning|particle|physics|landscape|slicing|all|none>";
		return true;
	}

	const FString& Arg = Tokens[1];

	if (EqualsIgnoreCase(Arg, "none"))
	{
		Flags = EStatFlags::None;
		OutMessage = "stat none: all overlays disabled";
		return true;
	}

	if (EqualsIgnoreCase(Arg, "all"))
	{
		Flags = EStatFlags::FPS | EStatFlags::Memory | EStatFlags::Profile | EStatFlags::Light | EStatFlags::Decal | EStatFlags::Landscape;
		OutMessage = "stat all: all overlays enabled";
		return true;
	}

	EStatFlags Target = EStatFlags::None;
	if (EqualsIgnoreCase(Arg, "fps"))
		Target = EStatFlags::FPS;
	else if (EqualsIgnoreCase(Arg, "memory"))
		Target = EStatFlags::Memory;
	else if (EqualsIgnoreCase(Arg, "profile"))
		Target = EStatFlags::Profile;
	else if (EqualsIgnoreCase(Arg, "light"))
		Target = EStatFlags::Light;
	else if (EqualsIgnoreCase(Arg, "decal"))
		Target = EStatFlags::Decal;
	else if (EqualsIgnoreCase(Arg, "skinning"))
		Target = EStatFlags::Skinning;
	else if (EqualsIgnoreCase(Arg, "particle"))
		Target = EStatFlags::Particle;
	else if (EqualsIgnoreCase(Arg, "physics"))
		Target = EStatFlags::Physics;
	else if (EqualsIgnoreCase(Arg, "landscape"))
		Target = EStatFlags::Landscape;
	else if (EqualsIgnoreCase(Arg, "slicing"))
		Target = EStatFlags::Slicing;

	if (Target == EStatFlags::None)
	{
		OutMessage = std::format("stat: unknown stat '{}'. Available: fps, memory, profile, light, decal, skinning, particle, physics, landscape, slicing, all, none", Arg);
		return true;
	}

	// UE와 같이 같은 명령을 다시 입력하면 해당 항목만 꺼진다.
	const bool bEnable = !HasFlag(Flags, Target);
	if (bEnable)
		Flags |= Target;
	else
		Flags &= ~Target;

	OutMessage = std::format("stat {}: {}", Arg, bEnable ? "on" : "off");
	return true;
}

uint64 FStatOverlay::GetObjectAllocationBytes()
{
	return FEngineStatics::TotalAllocationBytes;
}

uint32 FStatOverlay::GetObjectAllocationCount()
{
	return FEngineStatics::TotalAllocationCount;
}

// UObject 추적치는 엔진이 직접 센 값이라 텍스처·버퍼 같은 다른 할당이 빠진다.
// 전체 사용량은 OS에 직접 묻는다.
uint64 FStatOverlay::GetProcessWorkingSetBytes()
{
	PROCESS_MEMORY_COUNTERS Counters{};
	if (!GetProcessMemoryInfo(GetCurrentProcess(), &Counters, sizeof(Counters)))
		return 0;
	return static_cast<uint64>(Counters.WorkingSetSize);
}

// 콘솔 명령 (UE처럼 기능을 가진 런타임 코드에 둔다. 에디터 출력 로그와 게임이 같은 명령을 쓴다)
namespace
{
	FAutoConsoleCommand GStatCommand(
	    "STAT", "STAT <fps|memory|profile|light|decal|skinning|particle|physics|landscape|slicing|all|none>", "Toggle stat overlays",
	    [](const TArray<FString>&, const FString& Line)
	    {
			FString Message;
			FStatOverlay::ExecCommand(Line, Message);   // 해석은 엔진 쪽에 맡긴다
			FLog::Log(ELogVerbosity::Info, "{}", Message);
			return true; });
}

namespace
{
	uint64 GSlicingCurrentFrameId = 0;
	uint64 GSlicingNextEventId = 1;
	FSlicingEventRecord GLastSlicingEvent;
	FSlicingEventRecord GPendingCaptureSlicingEvent;
	bool GbHasPendingCaptureSlicingEvent = false;

	void UpdateFrameCompletion(FSlicingFrameRecord& Frame, uint64 CompletedFrameId, double ActualFrameMs)
	{
		if (!Frame.bValid || Frame.bFrameCompleted || Frame.FrameId != CompletedFrameId)
			return;
		Frame.FrameMs = ActualFrameMs;
		Frame.bFrameCompleted = true;
		Frame.bBudgetExceeded = ActualFrameMs > FSlicingEventRecord::FrameBudgetMs;
	}
}

void FSlicingStats::BeginFrame()
{
	++GSlicingCurrentFrameId;
}

void FSlicingStats::EndFrame(double ActualFrameMs)
{
	UpdateFrameCompletion(GLastSlicingEvent.CaptureCallbackFrame, GSlicingCurrentFrameId, ActualFrameMs);
	UpdateFrameCompletion(GLastSlicingEvent.ApplyFrame, GSlicingCurrentFrameId, ActualFrameMs);
	if (GbHasPendingCaptureSlicingEvent)
		UpdateFrameCompletion(GPendingCaptureSlicingEvent.CaptureCallbackFrame, GSlicingCurrentFrameId, ActualFrameMs);
}

uint64 FSlicingStats::GetCurrentFrameId()
{
	return GSlicingCurrentFrameId;
}

uint64 FSlicingStats::AllocateEventId()
{
	return GSlicingNextEventId++;
}

void FSlicingStats::RecordEvent(FSlicingEventRecord Event)
{
	Event.TotalDecomposeMs = 0.0;
	Event.TotalCellCutMs = 0.0;
	Event.TotalBoundaryBuildMs = 0.0;
	Event.TotalBufferPrepMs = Event.SpawnedBufferPrepMs;
	Event.TotalPhysicsCookRegMs = Event.SpawnedPhysicsCookRegMs;
	for (const FSlicingTargetRecord& Target : Event.Targets)
	{
		Event.TotalDecomposeMs += Target.DecomposeMs;
		Event.TotalCellCutMs += Target.CellCutMs;
		Event.TotalBoundaryBuildMs += Target.BoundaryBuildMs;
		Event.TotalBufferPrepMs += Target.BufferPrepMs;
		Event.TotalPhysicsCookRegMs += Target.PhysicsCookRegMs;
	}
	GLastSlicingEvent = std::move(Event);
}

void FSlicingStats::SetPendingCaptureEvent(FSlicingEventRecord Event)
{
	GPendingCaptureSlicingEvent = std::move(Event);
	GbHasPendingCaptureSlicingEvent = true;
}

bool FSlicingStats::ConsumePendingCaptureEvent(FSlicingEventRecord& OutEvent)
{
	if (!GbHasPendingCaptureSlicingEvent)
		return false;
	OutEvent = std::move(GPendingCaptureSlicingEvent);
	GPendingCaptureSlicingEvent = {};
	GbHasPendingCaptureSlicingEvent = false;
	return true;
}

const FSlicingEventRecord& FSlicingStats::GetLastEvent()
{
	return GLastSlicingEvent;
}

void FSlicingStats::Reset()
{
	GSlicingCurrentFrameId = 0;
	GSlicingNextEventId = 1;
	GLastSlicingEvent = {};
	GPendingCaptureSlicingEvent = {};
	GbHasPendingCaptureSlicingEvent = false;
}

const char* FSlicingStats::EventKindToString(ESlicingEventKind Kind)
{
	switch (Kind)
	{
	case ESlicingEventKind::Capture:
		return "Capture";
	case ESlicingEventKind::Placement:
		return "Placement";
	default:
		return "None";
	}
}

const char* FSlicingStats::TargetModeToString(ESlicingTargetMode Mode)
{
	switch (Mode)
	{
	case ESlicingTargetMode::FirstDecompose:
		return "FirstDecompose";
	case ESlicingTargetMode::InitialCacheReuse:
		return "CacheReuse";
	case ESlicingTargetMode::RemnantRecut:
		return "RemnantRecut";
	default:
		return "Unknown";
	}
}
