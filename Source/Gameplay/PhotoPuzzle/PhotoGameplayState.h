#pragma once

#include "Core/EngineString.h"
#include "Core/Types.h"
#include "Input/KeyCode.h"

enum class EHeldObjectState : uint8
{
	None,
	Item,
	Photo,
	Camera
};

namespace PhotoGameplayState
{
	enum class EPhotoHoldState : uint8
	{
		None,
		Ready,
		Aiming,
	};

	enum class EPhotoInputAction : uint8
	{
		None,
		ToggleCamera,
		ToggleCameraAim,
		Capture,
		ShowEmptyFilm,
		ToggleAspect,
		CyclePhoto,
		AimPhoto,
		StartPlacement,
		CancelAim,
		ToggleHeldPhoto
	};

	struct FPhotoSlotSummary
	{
		int32 PieceCount = 0;
		int32 CapturedActorCount = 0;
		bool bHasBackdrop = false;
	};

	struct FPhotoStateSnapshot
	{
		int32 InventoryCount = 0;
		int32 ActivePhotoIndex = -1;
		EPhotoHoldState HoldState = EPhotoHoldState::None;
		EHeldObjectState HeldState = EHeldObjectState::None;
		bool bHasHeldItem = false;
		bool bHasPhoto = false;
		bool bPhotoUsed = false;
		bool bPhotoPreviewDirty = false;
		bool bCapturePending = false;
		bool bCameraAiming = false;
		bool bPlaceHolding = false;
		bool bPlacementBlockedBySafety = false;
		float PlaceHoldTime = 0.0f;
		float PhotoRollAngle = 0.0f;
		float AimBlendAlpha = 0.0f;
		FString CaptureStatus;
		FString PlacementStatus;
		FPhotoSlotSummary ActiveSlot{};

		bool IsPhotoHeld() const { return HoldState != EPhotoHoldState::None; }
		bool IsPhotoAiming() const { return HoldState == EPhotoHoldState::Aiming; }
	};

	FString ComputeInstantCaptureStatus(const FPhotoSlotSummary& Slot);
	void ApplySyncActiveSlot(FPhotoStateSnapshot& State, const FPhotoSlotSummary* ActiveSlot);
	bool ApplySetPhotoHeld(FPhotoStateSnapshot& State, bool bInHeld);
	bool ApplySetCameraMode(FPhotoStateSnapshot& State, bool bActive);
	void ApplyToggleCameraAim(FPhotoStateSnapshot& State);
	void ApplyResetPhotoInput(FPhotoStateSnapshot& State);
	void ApplyCyclePhotoSelection(FPhotoStateSnapshot& State);
	EPhotoInputAction ResolvePhotoInput(EKeyCode Key, const FPhotoStateSnapshot& State, int32 RemainingFilm, bool bShutterPlaying);
	void ApplyAddPhoto(FPhotoStateSnapshot& State, const FPhotoSlotSummary& NewSlot, bool bHoldAfterAdd);
	void ApplyInstantCapture(FPhotoStateSnapshot& State, const FPhotoSlotSummary& NewSlot);
	void ApplyPlacementBlocked(FPhotoStateSnapshot& State, const FString& Reason);
	void ApplyUpdatePlacementSafety(FPhotoStateSnapshot& State, bool bAllowed, const FString& BlockedReason = {});
	void ApplyPlacementCommitted(FPhotoStateSnapshot& State, const FPhotoSlotSummary* NextActiveSlot);
}
