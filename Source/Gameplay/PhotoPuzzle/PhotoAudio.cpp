#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoAudio.h"

#include "Asset/AssetManager.h"
#include "Audio/SoundWave.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Engine/Engine.h"
#include "Engine/GameplayStatics.h"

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
	};
	static_assert(std::size(EventSounds) == static_cast<size_t>(PhotoAudio::EEvent::Count));

	double NextPlayTimes[std::size(EventSounds)]{};
}

// 이벤트의 WAV를 쿨다운에 맞춰 한 번 재생하고 재생 길이(초)를 반환한다.
float PhotoAudio::PlayOneShot(const UWorld* World, EEvent Event)
{
	const auto Index = static_cast<size_t>(Event);
	if (Index >= std::size(EventSounds) || !GEngine || !GEngine->GetMainAudioDevice())
		return 0.0f;

	const double Now = FPlatformTime::Seconds();
	if (Now < NextPlayTimes[Index])
		return 0.0f;

	const FEventSound& Sound = EventSounds[Index];
	USoundWave* Wave = UAssetManager::Get().LoadSound(Sound.WavePath);
	if (!Wave)
		return 0.0f;

	UGameplayStatics::PlaySound2D(World, Wave, 1.0f, 1.0f, 0.0f, Sound.bIsUISound);
	NextPlayTimes[Index] = FPlatformTime::Seconds() + Sound.CooldownSeconds;
	return Wave->GetDuration();
}
