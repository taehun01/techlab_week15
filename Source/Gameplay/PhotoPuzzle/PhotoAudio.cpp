#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoAudio.h"

#include "Asset/AssetManager.h"
#include "Audio/SoundWave.h"
#include "Components/AudioComponent.h"
#include "Core/Misc/Paths.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Engine/Engine.h"
#include "Engine/GameplayStatics.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

#include <iterator>

namespace
{
	struct FEventSound
	{
		const char* WavePath;
		double CooldownSeconds;
		bool bIsUISound;
	};

	constexpr FEventSound EventSounds[] = {
		{"Content/PhotoPuzzle/Audio/MenuClick.wav", 0.07, true}, // MenuClick
		{"Content/PhotoPuzzle/Audio/CameraEnter.wav", 0.12, false},
		{"Content/PhotoPuzzle/Audio/CameraExit.wav", 0.12, false},
		{"Content/PhotoPuzzle/Audio/Shutter.wav", 0.14, false},
		{"Content/PhotoPuzzle/Audio/PhotoLift.wav", 0.13, false},
		{"Content/PhotoPuzzle/Audio/PhotoCycle.wav", 0.12, false},
		{"Content/PhotoPuzzle/Audio/PhotoRotate.wav", 0.07, false},
		{"Content/PhotoPuzzle/Audio/PlacementCommit.wav", 0.0, false},
		{"Content/PhotoPuzzle/Audio/FilterSwitch.wav", 0.16, false},
		{"Content/PhotoPuzzle/Audio/Footstep.wav", 0.14, false},
		{"Content/PhotoPuzzle/Audio/Jump.wav", 0.15, false},
		{"Content/PhotoPuzzle/Audio/Land.wav", 0.15, false},
		{"Content/PhotoPuzzle/Audio/BatteryPickUp.wav", 0.13, false},
		{"Content/PhotoPuzzle/Audio/BatteryDrop.wav", 0.16, false},
		{"Content/PhotoPuzzle/Audio/PowerPadOn.wav", 0.0, false},
		{"Content/PhotoPuzzle/Audio/PowerPadOff.wav", 0.0, false},
		{"Content/PhotoPuzzle/Audio/PowerDoorOpen.wav", 0.0, false},
		{"Content/PhotoPuzzle/Audio/PowerDoorClose.wav", 0.0, false},
		{"Content/PhotoPuzzle/Audio/Copier.wav", 0.48, false},
		{"Content/PhotoPuzzle/Audio/FixedCameraTimer.wav", 0.12, false},
		{"Content/PhotoPuzzle/Audio/Gramophone.wav", 0.52, false},
		{"Content/PhotoPuzzle/Audio/PropInteract.wav", 0.13, false},
		{"Content/PhotoPuzzle/Audio/PortalActivate.wav", 0.0, false},
		{"Content/PhotoPuzzle/Audio/PortalEnter.wav", 0.35, false},
		{"Content/PhotoPuzzle/Audio/PortalExpand.wav", 0.70, false},
		{"Content/PhotoPuzzle/Audio/MenuHover.wav", 0.09, true},
		{"Content/PhotoPuzzle/Audio/BridgeCollapse.wav", 0.0, false},
		{"Content/PhotoPuzzle/Audio/RadioStatic.wav", 0.60, false},
	};
	static_assert(std::size(EventSounds) == static_cast<size_t>(PhotoAudio::EEvent::Count));

	struct FLoopSound
	{
		const char* WavePath;
		float Volume;
		bool bPlayWhenPaused;
	};

	constexpr FLoopSound LoopSounds[] = {
		{"Content/PhotoPuzzle/Audio/RewindLoop.wav", 0.50f, false},
		{"Content/PhotoPuzzle/Audio/MenuMusic.wav", 0.40f, true},
		{"Content/PhotoPuzzle/Audio/HubMusic.wav", 0.38f, true},
		{"Content/PhotoPuzzle/Audio/StudioMusic.wav", 0.38f, true},
		{"Content/PhotoPuzzle/Audio/CircuitMusic.wav", 0.36f, true},
		{"Content/PhotoPuzzle/Audio/FinaleMusic.wav", 0.40f, true},
	};
	static_assert(std::size(LoopSounds) == static_cast<size_t>(PhotoAudio::ELoop::Count));

	PhotoAudio::FEventCooldowns EventCooldowns;

	// 월드 정리 중이거나 이벤트 쿨다운이 남아 있으면 WAV 요청을 건너뛴다.
	USoundWave* RequestWave(const UWorld* World, PhotoAudio::EEvent Event)
	{
		if (!GEngine || !GEngine->GetMainAudioDevice() || (World && World->IsTearingDown()) ||
			!EventCooldowns.CanPlay(Event, FPlatformTime::Seconds()))
			return nullptr;

		const FEventSound& Sound = EventSounds[static_cast<size_t>(Event)];
		USoundWave* Wave = UAssetManager::Get().LoadSound(Sound.WavePath);
		if (Wave)
			EventCooldowns.MarkPlayed(Event, FPlatformTime::Seconds());
		return Wave;
	}
}

// 이벤트의 다음 재생 가능 시각이 지났는지 확인한다.
bool PhotoAudio::FEventCooldowns::CanPlay(EEvent Event, double Now) const
{
	const auto Index = static_cast<size_t>(Event);
	return Index < std::size(EventSounds) && Now >= NextPlayTimes[Index];
}

// 재생한 이벤트에만 그 이벤트의 쿨다운을 설정한다.
void PhotoAudio::FEventCooldowns::MarkPlayed(EEvent Event, double Now)
{
	const auto Index = static_cast<size_t>(Event);
	if (Index < std::size(EventSounds))
		NextPlayTimes[Index] = Now + EventSounds[Index].CooldownSeconds;
}

// 이벤트의 WAV를 쿨다운에 맞춰 한 번 재생하고 재생 길이(초)를 반환한다.
float PhotoAudio::PlayOneShot(const UWorld* World, EEvent Event)
{
	USoundWave* Wave = RequestWave(World, Event);
	if (!Wave)
		return 0.0f;

	UGameplayStatics::PlaySound2D(World, Wave, 1.0f, 1.0f, 0.0f, EventSounds[static_cast<size_t>(Event)].bIsUISound);
	return Wave->GetDuration();
}

// 퍼즐 오브젝트의 위치에서 거리 감쇠가 적용되는 단발음을 재생한다.
void PhotoAudio::PlayOneShotAtLocation(const UWorld* World, const FVector& Location, EEvent Event)
{
	if (World)
		if (USoundWave* Wave = RequestWave(World, Event))
			UGameplayStatics::PlaySoundAtLocation(World, Wave, Location);
}

// 씬 파일 이름으로 캠페인 구간에 해당하는 BGM을 고른다.
PhotoAudio::ELoop PhotoAudio::GetStageMusic(const UWorld& World)
{
	const FString Map = FPaths::ToUtf8(FPaths::FromUtf8(World.URL.Map).stem());
	if (Map == "VF_StageHub" || Map.starts_with("VF_00_"))
		return ELoop::HubMusic;
	if (Map.starts_with("VF_01_") || Map.starts_with("VF_02_") || Map.starts_with("VF_03_") || Map == "VF_StyleJourney")
		return ELoop::StudioMusic;
	if (Map.starts_with("VF_04_") || Map.starts_with("VF_05_"))
		return ELoop::CircuitMusic;
	if (Map.starts_with("VF_06_"))
		return ELoop::FinaleMusic;
	return ELoop::Count;
}

// 월드에 소속된 오디오 컴포넌트에서 루프를 한 번 시작하거나 진행 중인 페이드를 취소한다.
void PhotoAudio::FLoop::Start(AActor& Owner, ELoop Loop)
{
	const auto Index = static_cast<size_t>(Loop);
	const UWorld* World = Owner.GetWorld();
	if (Index >= std::size(LoopSounds) || !World || World->IsTearingDown() || !GEngine || !GEngine->GetMainAudioDevice())
		return;

	const FLoopSound& Sound = LoopSounds[Index];
	if (Source && CurrentLoop == Loop && Source->IsPlaying())
	{
		FadeEndsAt = 0.0;
		Source->SetVolumeMultiplier(Sound.Volume);
		return;
	}

	USoundWave* Wave = UAssetManager::Get().LoadSound(Sound.WavePath);
	if (!Wave)
		return;
	if (!Source)
	{
		Source = Cast<UAudioComponent>(Owner.AddComponent(UAudioComponent::StaticClass(), NAME_None, false));
		if (!Source)
			return;
		Source->SetAutoActivate(false);
		Source->bAllowSpatialization = false;
		Source->bLooping = true;
		Source->RegisterComponent();
	}

	Stop();
	CurrentLoop = Loop;
	Source->bIsUISound = Sound.bPlayWhenPaused;
	Source->SetSound(Wave);
	Source->SetVolumeMultiplier(Sound.Volume);
	Source->Play();
}

// 재생 중인 루프의 현재 음량에서 페이드아웃을 예약한다.
void PhotoAudio::FLoop::FadeOut(float Seconds, double Now)
{
	if (!Source || !Source->IsPlaying() || FadeEndsAt > 0.0)
		return;
	if (Seconds <= 0.0f)
	{
		Stop();
		return;
	}
	FadeStartVolume = Source->VolumeMultiplier;
	FadeDuration = Seconds;
	FadeEndsAt = Now + Seconds;
}

// 실제 경과 시간에 맞춰 루프 음량을 줄이고 페이드가 끝나면 정지한다.
void PhotoAudio::FLoop::Tick(double Now)
{
	if (FadeEndsAt <= 0.0)
		return;
	const double Remaining = FadeEndsAt - Now;
	if (Remaining <= 0.0)
		Stop();
	else
		Source->SetVolumeMultiplier(FadeStartVolume * static_cast<float>(Remaining / FadeDuration));
}

// 페이드를 취소하고 이 컴포넌트의 루프를 정지한다.
void PhotoAudio::FLoop::Stop()
{
	FadeEndsAt = 0.0;
	if (Source)
		Source->Stop();
}
