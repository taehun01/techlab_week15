#pragma once

#include "Core/Types.h"

class AActor;
class UAudioComponent;
class UWorld;
struct FVector;

namespace PhotoAudio
{
	enum class EEvent : uint8
	{
		MenuClick,
		CameraEnter,
		CameraExit,
		Shutter,
		PhotoLift,
		PhotoCycle,
		PhotoRotate,
		PlacementCommit,
		FilterSwitch,
		Footstep,
		Jump,
		Land,
		BatteryPickUp,
		BatteryDrop,
		PowerPadOn,
		PowerPadOff,
		PowerDoorOpen,
		PowerDoorClose,
		Copier,
		FixedCameraTimer,
		Gramophone,
		PropInteract,
		PortalActivate,
		PortalEnter,
		PortalExpand,
		MenuHover,
		BridgeCollapse,
		RadioStatic,
		Count,
	};

	float PlayOneShot(const UWorld* World, EEvent Event);
	void PlayOneShotAtLocation(const UWorld* World, const FVector& Location, EEvent Event);

	class FEventCooldowns
	{
	public:
		bool CanPlay(EEvent Event, double Now) const;
		void MarkPlayed(EEvent Event, double Now);

	private:
		double NextPlayTimes[static_cast<uint8>(EEvent::Count)]{};
	};

	enum class ELoop : uint8
	{
		Rewind,
		MenuMusic,
		HubMusic,
		StudioMusic,
		CircuitMusic,
		FinaleMusic,
		Count,
	};

	ELoop GetStageMusic(const UWorld& World);

	class FLoop
	{
	public:
		void Start(AActor& Owner, ELoop Loop);
		void FadeOut(float Seconds, double Now);
		void Tick(double Now);
		void Stop();

	private:
		UAudioComponent* Source = nullptr;
		ELoop CurrentLoop = ELoop::Count;
		double FadeEndsAt = 0.0;
		float FadeDuration = 0.0f;
		float FadeStartVolume = 0.0f;
	};
}
