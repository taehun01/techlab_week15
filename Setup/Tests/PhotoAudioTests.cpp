#include "EnginePCH.h"
#include "Audio/AudioDevice.h"
#include "Audio/SoundWave.h"
#include "Components/AudioComponent.h"
#include "Core/Misc/Paths.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Engine/GameEngine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Gameplay/PhotoPuzzle/PhotoAudio.h"
#include "Physics/PhysicsSystem.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <iterator>
#include <string_view>
#include <vector>

namespace
{
	using PhotoAudio::EEvent;
	using PhotoAudio::ELoop;
	constexpr uint32 BlockFrames = 128;
	constexpr uint32 OutputSampleRate = 24000;

	class FBufferAudioPlatform final : public IAudioPlatformInterface
	{
	public:
		// 실제 장치를 열지 않고 믹서 콜백을 보관한다.
		bool OpenAudioStream(const FAudioStreamParams& InParams, FAudioRenderCallback InCallback) override
		{
			Params = InParams;
			Params.SampleRate = OutputSampleRate;
			Params.NumChannels = 1;
			RenderCallback = std::move(InCallback);
			return true;
		}

		// 메모리 출력 스트림을 시작할 수 있음을 알린다.
		bool StartAudioStream() override { return true; }
		// 메모리 출력에는 중지할 백그라운드 스레드가 없다.
		void StopAudioStream() override {}
		// 장치 정리 시 믹서 콜백을 놓는다.
		void CloseAudioStream() override { RenderCallback = {}; }
		// 테스트 출력의 샘플레이트와 채널 수를 제공한다.
		const FAudioStreamParams& GetStreamParams() const override { return Params; }

		// 필요한 프레임만 동기적으로 믹싱해 샘플을 반환한다.
		std::vector<float> Render(uint32 Frames = BlockFrames)
		{
			std::vector<float> Output(Frames, 0.0f);
			RenderCallback(Output.data(), Frames, Params.NumChannels);
			return Output;
		}

	private:
		FAudioStreamParams Params;
		FAudioRenderCallback RenderCallback;
	};

	// 실패한 계약과 대상을 출력하고 결과를 반환한다.
	bool Check(bool bPassed, std::string_view Message)
	{
		if (!bPassed)
			std::cerr << "[FAIL] " << Message << '\n';
		return bPassed;
	}

	// 출력 버퍼에 들을 수 있는 샘플이 없는지 확인한다.
	bool IsSilent(const std::vector<float>& Output)
	{
		return std::all_of(Output.begin(), Output.end(), [](float Sample) { return std::abs(Sample) < 1.0e-6f; });
	}

	// 모노 출력에 맞춰 WAV의 두 채널을 평균한다.
	float GetMonoSample(const USoundWave& Wave, uint64 Frame)
	{
		const auto Index = static_cast<int32>(Frame * Wave.NumChannels);
		return Wave.NumChannels == 1 ? Wave.PCMData[Index] : 0.5f * (Wave.PCMData[Index] + Wave.PCMData[Index + 1]);
	}

	// 실제 믹서 출력을 해당 시점의 WAV를 리샘플한 값과 비교한다.
	bool MatchesWave(const std::vector<float>& Output, const USoundWave& Wave, float Volume, uint32 FirstOutputFrame = 0)
	{
		if (!Wave.SampleRate || !Wave.NumFrames || (Wave.NumChannels != 1 && Wave.NumChannels != 2))
			return false;
		const double Step = static_cast<double>(Wave.SampleRate) / OutputSampleRate;
		for (size_t Index = 0; Index < Output.size(); ++Index)
		{
			const double Position = std::fmod((FirstOutputFrame + Index) * Step, static_cast<double>(Wave.NumFrames));
			const auto Frame = static_cast<uint64>(Position);
			const float Current = GetMonoSample(Wave, Frame);
			const float Next = GetMonoSample(Wave, (Frame + 1) % Wave.NumFrames);
			const float Expected = std::lerp(Current, Next, static_cast<float>(Position - Frame)) * Volume;
			if (std::abs(Output[Index] - Expected) > 1.0e-5f)
				return false;
		}
		return true;
	}

	// 루프가 액터에 등록한 오디오 컴포넌트를 찾는다.
	UAudioComponent* FindAudioComponent(const AActor& Owner)
	{
		for (UActorComponent* Component : Owner.GetComponents())
			if (auto* Audio = Cast<UAudioComponent>(Component))
				return Audio;
		return nullptr;
	}

	// 재생 전후와 정확한 만료 시각의 이벤트별 쿨다운을 검증한다.
	bool CheckCooldowns()
	{
		PhotoAudio::FEventCooldowns Cooldowns;
		constexpr double Start = 10.0;
		bool bPassed = Check(Cooldowns.CanPlay(EEvent::MenuClick, Start), "First click must be allowed");
		bPassed &= Check(Cooldowns.CanPlay(EEvent::MenuClick, Start), "Checking must not consume the cooldown");
		Cooldowns.MarkPlayed(EEvent::MenuClick, Start);
		bPassed &= Check(!Cooldowns.CanPlay(EEvent::MenuClick, Start + 0.069), "Duplicate click must be blocked");
		bPassed &= Check(Cooldowns.CanPlay(EEvent::MenuClick, Start + 0.07), "Click must be allowed at its deadline");
		bPassed &= Check(Cooldowns.CanPlay(EEvent::MenuHover, Start), "Click cooldown must not block hover");
		Cooldowns.MarkPlayed(EEvent::PlacementCommit, Start);
		bPassed &= Check(Cooldowns.CanPlay(EEvent::PlacementCommit, Start), "Zero cooldown must allow another committed placement");
		bPassed &= Check(!Cooldowns.CanPlay(EEvent::Count, Start), "Out-of-range event must be rejected");
		return bPassed;
	}

	// 모든 단발음·루프의 WAV를 실제 재생 경로로 로드하고 캠페인 BGM 선택을 확인한다.
	bool CheckMappings(UWorld& World, AActor& Owner, FAudioDevice& Device, FBufferAudioPlatform& Output)
	{
		bool bPassed = true;
		for (uint8 Index = 0; Index < static_cast<uint8>(EEvent::Count); ++Index)
		{
			bPassed &= Check(PhotoAudio::PlayOneShot(&World, static_cast<EEvent>(Index)) > 0.0f,
				"Event " + std::to_string(Index) + " must decode a WAV and return its duration");
		}
		bPassed &= Check(PhotoAudio::PlayOneShot(&World, EEvent::Count) == 0.0f, "Invalid event must not play");
		bPassed &= Check(PhotoAudio::PlayOneShot(&World, EEvent::PlacementCommit) > 0.0f, "Committed placement must allow another one-shot without delay");
		Device.Flush(&World);
		bPassed &= Check(IsSilent(Output.Render()), "Flushed one-shots must produce no samples");
		Device.Update(true);

		const char* LoopAssets[] = {"RewindLoop", "MenuMusic", "HubMusic", "StudioMusic", "CircuitMusic", "FinaleMusic"};
		static_assert(std::size(LoopAssets) == static_cast<uint8>(ELoop::Count));
		PhotoAudio::FLoop Loop;
		for (uint8 Index = 0; Index < static_cast<uint8>(ELoop::Count); ++Index)
		{
			const ELoop Track = static_cast<ELoop>(Index);
			Loop.Start(Owner, Track);
			UAudioComponent* Source = FindAudioComponent(Owner);
			const auto* Wave = Source ? Cast<USoundWave>(Source->GetSound()) : nullptr;
			bPassed &= Check(Source && Wave && Source->IsPlaying() && Source->bLooping && Wave->GetDuration() > 0.0f &&
				FPaths::FromUtf8(Wave->SourcePath).stem() == LoopAssets[Index], "Loop must load and play: " + FString(LoopAssets[Index]));
			bPassed &= Check(Source && Source->bIsUISound == (Track != ELoop::Rewind), "Only BGM loops must continue during pause");
			Loop.Stop();
			bPassed &= Check(Source && !Source->IsPlaying(), "Explicit stop must remove the active loop");
		}
		bPassed &= Check(IsSilent(Output.Render()), "Start followed by stop before a mix must be silent");
		Device.Update(true);

		struct FStageMusicCase { const char* Map; ELoop Track; };
		const FStageMusicCase Stages[] = {
			{"VF_00_PrologueHub.scene", ELoop::HubMusic},
			{"VF_StageHub.scene", ELoop::HubMusic},
			{"VF_01_AharonStudio.scene", ELoop::StudioMusic},
			{"VF_02_RotationCourtyard.scene", ELoop::StudioMusic},
			{"VF_03_SketchAndPerspective.scene", ELoop::StudioMusic},
			{"VF_04_HubCopier.scene", ELoop::CircuitMusic},
			{"VF_05_Ch2FixedCamPower.scene", ELoop::CircuitMusic},
			{"VF_06_Ch3InstantCamFinale.scene", ELoop::FinaleMusic},
			{"AudioTest.scene", ELoop::Count},
		};
		for (const FStageMusicCase& Stage : Stages)
		{
			World.URL.Map = FString("Content/Scenes/") + Stage.Map;
			bPassed &= Check(PhotoAudio::GetStageMusic(World) == Stage.Track, World.URL.Map);
		}
		return bPassed;
	}

	// 믹싱한 샘플로 루프 유지·중복 시작·일시정지를 확인하고 페이드의 수명을 검증한다.
	bool CheckRewindLoop(UWorld& World, AActor& Owner, FAudioDevice& Device, FBufferAudioPlatform& Output)
	{
		PhotoAudio::FLoop Rewind;
		Rewind.Start(Owner, ELoop::Rewind);
		UAudioComponent* Source = FindAudioComponent(Owner);
		const auto* Wave = Source ? Cast<USoundWave>(Source->GetSound()) : nullptr;
		if (!Check(Source && Wave && Wave->SampleRate, "Rewind must provide a decoded loop"))
			return false;
		const auto CycleFrames = static_cast<uint32>(std::ceil(static_cast<double>(Wave->NumFrames) * OutputSampleRate / Wave->SampleRate));
		if (!Check(CycleFrames > 3 * BlockFrames, "Rewind loop must be long enough to check continuity"))
			return false;

		const float Volume = Source->VolumeMultiplier;
		bool bPassed = Check(MatchesWave(Output.Render(), *Wave, Volume), "Rewind must start a single source at the start of the WAV");
		Rewind.Start(Owner, ELoop::Rewind);
		bPassed &= Check(MatchesWave(Output.Render(), *Wave, Volume, BlockFrames), "Duplicate start must neither restart nor layer the loop");

		World.SetPaused(true);
		Device.Update(true);
		bPassed &= Check(IsSilent(Output.Render()), "World pause must mute gameplay loops even when the device is ticking");
		World.SetPaused(false);
		Device.Update(true);
		bPassed &= Check(MatchesWave(Output.Render(), *Wave, Volume, 2 * BlockFrames), "Resume must continue at the paused sample");
		Output.Render(CycleFrames - 3 * BlockFrames);
		bPassed &= Check(MatchesWave(Output.Render(), *Wave, Volume, CycleFrames), "Rewind must wrap after the final WAV sample");

		Rewind.FadeOut(0.25f, 10.0);
		Rewind.Tick(10.125);
		bPassed &= Check(Source->IsPlaying() && std::abs(Source->VolumeMultiplier - Volume * 0.5f) < 1.0e-5f,
			"Halfway through fade the loop must be playing at half gain");
		Rewind.Start(Owner, ELoop::Rewind);
		Rewind.Tick(10.25);
		bPassed &= Check(Source->IsPlaying() && MatchesWave(Output.Render(), *Wave, Volume, CycleFrames + BlockFrames),
			"Starting during fade must cancel it and keep the same playback cursor");
		Rewind.FadeOut(0.25f, 11.0);
		Rewind.FadeOut(1.0f, 11.1);
		Rewind.Tick(11.25);
		bPassed &= Check(!Source->IsPlaying(), "Repeat fade requests must not extend the original stop time");
		Output.Render();
		bPassed &= Check(IsSilent(Output.Render()), "Finished fade must leave no active audio in the mixer");
		Rewind.Start(Owner, ELoop::Rewind);
		bPassed &= Check(MatchesWave(Output.Render(), *Wave, Volume), "Starting after a completed fade must play from the beginning");
		Rewind.Stop();
		Rewind.Stop();
		Output.Render();
		bPassed &= Check(IsSilent(Output.Render()), "Repeated stop must leave no active audio in the mixer");
		Device.Update(true);
		return bPassed;
	}

	// 맵 교체에 쓰이는 월드 정리와 PIE 컨텍스트 종료 후 믹서 출력을 검증한다.
	bool CheckWorldHandoff(UEngine& Engine, UWorld*& StageWorld, UWorld*& MenuWorld, FBufferAudioPlatform& Output)
	{
		AActor* StageOwner = StageWorld->SpawnActor<AActor>();
		AActor* MenuOwner = MenuWorld->SpawnActor<AActor>();
		if (!Check(StageOwner && MenuOwner, "Both worlds must contain a loop owner"))
			return false;
		FAudioDevice& Device = *Engine.GetMainAudioDevice();
		PhotoAudio::FLoop StageMusic;
		PhotoAudio::FLoop Rewind;
		PhotoAudio::FLoop MenuMusic;
		StageMusic.Start(*StageOwner, ELoop::CircuitMusic);
		StageWorld->SetPaused(true);
		Device.Update(true);
		bool bPassed = Check(!IsSilent(Output.Render()), "BGM must continue while the stage is paused");
		Device.SetTransientPrimaryVolume(0.0f);
		bPassed &= Check(IsSilent(Output.Render()), "Master mute must apply immediately to a running BGM");
		Device.SetTransientPrimaryVolume(1.0f);
		bPassed &= Check(!IsSilent(Output.Render()), "Restoring master volume must unmute the running BGM");
		StageWorld->SetPaused(false);
		Rewind.Start(*StageOwner, ELoop::Rewind);
		Output.Render();

		Engine.DestroyWorld(StageWorld);
		StageWorld = nullptr;
		MenuMusic.Start(*MenuOwner, ELoop::MenuMusic);
		UAudioComponent* Source = FindAudioComponent(*MenuOwner);
		const auto* Wave = Source ? Cast<USoundWave>(Source->GetSound()) : nullptr;
		bPassed &= Check(Wave && MatchesWave(Output.Render(), *Wave, Source->VolumeMultiplier),
			"The first menu buffer must contain only the new BGM, with no old BGM or rewind tail");

		FWorldContext& PieContext = Engine.CreateNewWorldContext(EWorldType::PIE);
		PieContext.SetCurrentWorld(MenuWorld);
		Engine.DestroyWorldContext(MenuWorld);
		MenuWorld = nullptr;
		bPassed &= Check(IsSilent(Output.Render()), "PIE teardown must stop the remaining BGM before the next mix");
		return bPassed;
	}
}

// 오디오 장치 없이 사운드 계약을 실행하고 실패 시 0이 아닌 코드를 반환한다.
int wmain(int Argc, wchar_t* Argv[])
{
	FPlatformTime::InitTiming();
	if (!Check(Argc == 2, "Usage: PhotoAudioTests <path-to-MyProject.kproject>"))
		return 1;
	if (!Check(FPaths::InitEngineDir() && FPaths::SetProject(Argv[1]), "Test project and engine resources must be available"))
		return 1;

	bool bPassed = CheckCooldowns();
	FPhysicsSystem Physics;
	if (!Check(Physics.Init(), "Physics SDK must initialize for headless worlds"))
		return 1;
	TUniquePtr<UGameEngine> Engine(NewObject<UGameEngine>());
	if (!Check(Engine != nullptr, "Engine object must be available"))
		return 1;
	// PIE 월드를 만들 때 렌더러나 엔진 루프에 접근하지 않도록 테스트 엔진은 그 뒤에 설치한다.
	UWorld* Stage = UWorld::CreateWorld(EWorldType::Game, false, FName("AudioStage"), &Physics);
	UWorld* Menu = UWorld::CreateWorld(EWorldType::PIE, false, FName("AudioMenu"), &Physics);
	GEngine = Engine.get();
	auto Platform = MakeUnique<FBufferAudioPlatform>();
	FBufferAudioPlatform* Output = Platform.get();
	Engine->InitializeAudioDevice(std::move(Platform));
	FAudioDevice* Device = Engine->GetMainAudioDevice();
	if (Check(Stage && Menu && Device, "Headless worlds and in-memory output must initialize"))
	{
		AActor* MappingOwner = Stage->SpawnActor<AActor>();
		AActor* RewindOwner = Stage->SpawnActor<AActor>();
		if (Check(MappingOwner && RewindOwner, "Test stage must contain two loop owners"))
		{
			bPassed &= CheckMappings(*Stage, *MappingOwner, *Device, *Output);
			bPassed &= CheckRewindLoop(*Stage, *RewindOwner, *Device, *Output);
			bPassed &= CheckWorldHandoff(*Engine, Stage, Menu, *Output);
		}
		else
			bPassed = false;
	}
	else
		bPassed = false;

	Engine->DestroyWorld(Stage);
	Engine->DestroyWorld(Menu);
	Engine->ShutdownAudioDevice();
	GEngine = nullptr;
	return bPassed ? 0 : 1;
}
