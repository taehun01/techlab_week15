#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoGameplayState.h"

namespace PhotoGameplayState
{
	FString ComputeInstantCaptureStatus(const FPhotoSlotSummary& Slot)
	{
		return (Slot.PieceCount <= 0 && Slot.CapturedActorCount <= 0)
			? "사진을 촬영했습니다. 담긴 촬영 대상이 없습니다."
			: "사진을 촬영했습니다.";
	}

	void ApplySyncActiveSlot(FPhotoStateSnapshot& State, const FPhotoSlotSummary* ActiveSlot)
	{
		if (!ActiveSlot || State.ActivePhotoIndex < 0 || State.ActivePhotoIndex >= State.InventoryCount)
		{
			State.ActiveSlot = FPhotoSlotSummary{};
			State.bHasPhoto = false;
			State.bPhotoUsed = true;
			State.bPhotoPreviewDirty = true;
			return;
		}

		State.ActiveSlot = *ActiveSlot;
		State.bHasPhoto = true;
		State.bPhotoUsed = false;
		State.bPhotoPreviewDirty = true;
	}

	bool ApplySetPhotoHeld(FPhotoStateSnapshot& State, bool bInHeld)
	{
		if (bInHeld && (!State.bHasPhoto || State.bPhotoUsed ||
			State.HeldState == EHeldObjectState::Item || State.HeldState == EHeldObjectState::Camera))
			return false;

		State.PlacementStatus.clear();
		State.bPlacementBlockedBySafety = false;
		State.bPlaceHolding = false;
		State.PlaceHoldTime = 0.0f;
		State.PhotoRollAngle = 0.0f;
		State.AimBlendAlpha = 0.0f;
		if (bInHeld)
		{
			State.HoldState = EPhotoHoldState::Ready;
			State.HeldState = EHeldObjectState::Photo;
			if (State.bPhotoPreviewDirty)
			{
				State.bPhotoPreviewDirty = false;
				return true;
			}
			return false;
		}

		State.HoldState = EPhotoHoldState::None;
		if (State.HeldState == EHeldObjectState::Photo)
			State.HeldState = State.bHasHeldItem ? EHeldObjectState::Item : EHeldObjectState::None;
		return false;
	}

	void ApplyAddPhoto(FPhotoStateSnapshot& State, const FPhotoSlotSummary& NewSlot, bool bHoldAfterAdd)
	{
		++State.InventoryCount;
		State.ActivePhotoIndex = State.InventoryCount - 1;
		ApplySyncActiveSlot(State, &NewSlot);
		ApplySetPhotoHeld(State, bHoldAfterAdd);
	}

	// 손에 든 사진을 내리고 카메라를 들거나, 카메라를 내려 맨손으로 돌아간다.
	bool ApplySetCameraMode(FPhotoStateSnapshot& State, bool bActive)
	{
		const bool bCameraMode = State.HeldState == EHeldObjectState::Camera;
		if (bActive == bCameraMode || State.HeldState == EHeldObjectState::Item)
			return false;
		if (bActive)
			ApplySetPhotoHeld(State, false);
		else
			State.bCapturePending = false;
		State.HeldState = bActive ? EHeldObjectState::Camera : EHeldObjectState::None;
		State.bCameraAiming = false;
		State.CaptureStatus.clear();
		return true;
	}

	// 카메라를 든 상태에서 눈앞 뷰파인더와 손 위치를 전환한다.
	void ApplyToggleCameraAim(FPhotoStateSnapshot& State)
	{
		if (State.HeldState == EHeldObjectState::Camera)
			State.bCameraAiming = !State.bCameraAiming;
	}

	// 일시정지와 리와인드 진입 시 카메라 모드·촬영 요청·배치 홀드를 해제한다.
	void ApplyResetPhotoInput(FPhotoStateSnapshot& State)
	{
		ApplySetCameraMode(State, false);
		State.bCapturePending = false;
		State.bCameraAiming = false;
		State.bPlaceHolding = false;
		State.PlaceHoldTime = 0.0f;
	}

	// 여러 사진을 들고 있을 때 다음 슬롯으로 순환하고 이전 배치 홀드를 지운다.
	void ApplyCyclePhotoSelection(FPhotoStateSnapshot& State)
	{
		if (!State.IsPhotoHeld() || State.InventoryCount < 2)
			return;
		State.ActivePhotoIndex = (State.ActivePhotoIndex + 1) % State.InventoryCount;
		State.bPlaceHolding = false;
		State.PlaceHoldTime = 0.0f;
		State.PlacementStatus.clear();
		State.bPlacementBlockedBySafety = false;
		State.PhotoRollAngle = 0.0f;
	}

	// 같은 입력을 카메라 모드와 사진 조작 상태에 맞는 동작으로 해석한다.
	EPhotoInputAction ResolvePhotoInput(EKeyCode Key, const FPhotoStateSnapshot& State, int32 RemainingFilm, bool bShutterPlaying)
	{
		if (Key == EKeyCode::F)
			return State.HeldState == EHeldObjectState::Item ? EPhotoInputAction::None : EPhotoInputAction::ToggleCamera;
		if (State.HeldState == EHeldObjectState::Camera)
		{
			if (Key == EKeyCode::RButton)
				return EPhotoInputAction::ToggleCameraAim;
			if (State.bCapturePending)
				return EPhotoInputAction::None;
			if (Key == EKeyCode::LButton && RemainingFilm == 0)
				return EPhotoInputAction::ShowEmptyFilm;
			if (!bShutterPlaying && Key == EKeyCode::LButton)
				return EPhotoInputAction::Capture;
			if (!bShutterPlaying && Key == EKeyCode::H)
				return EPhotoInputAction::ToggleAspect;
			return EPhotoInputAction::None;
		}
		if (Key == EKeyCode::LButton && State.IsPhotoHeld())
			return State.IsPhotoAiming() ? EPhotoInputAction::StartPlacement : EPhotoInputAction::AimPhoto;
		if (Key == EKeyCode::RButton && State.IsPhotoAiming())
			return EPhotoInputAction::CancelAim;
		if (State.HeldState == EHeldObjectState::Item || State.bCapturePending)
			return EPhotoInputAction::None;
		if (Key == EKeyCode::Q && State.InventoryCount > 0)
			return EPhotoInputAction::CyclePhoto;
		if (Key == EKeyCode::RButton && State.bHasPhoto && !State.bPhotoUsed)
			return EPhotoInputAction::ToggleHeldPhoto;
		return EPhotoInputAction::None;
	}

	void ApplyInstantCapture(FPhotoStateSnapshot& State, const FPhotoSlotSummary& NewSlot)
	{
		ApplyAddPhoto(State, NewSlot, false);
		State.bCapturePending = false;
		State.CaptureStatus = ComputeInstantCaptureStatus(State.ActiveSlot);
	}

	void ApplyPlacementBlocked(FPhotoStateSnapshot& State, const FString& Reason)
	{
		State.PlacementStatus = Reason;
		State.bPlacementBlockedBySafety = true;
	}

	void ApplyUpdatePlacementSafety(FPhotoStateSnapshot& State, bool bAllowed, const FString& BlockedReason)
	{
		if (!bAllowed)
		{
			ApplyPlacementBlocked(State, BlockedReason.empty()
				? FString("안전하게 설 공간이 없어 사진을 배치할 수 없습니다.")
				: BlockedReason);
		}
		else if (State.bPlacementBlockedBySafety)
		{
			State.PlacementStatus.clear();
			State.bPlacementBlockedBySafety = false;
		}
	}

	void ApplyPlacementCommitted(FPhotoStateSnapshot& State, const FPhotoSlotSummary* NextActiveSlot)
	{
		if (State.ActivePhotoIndex >= 0 && State.ActivePhotoIndex < State.InventoryCount)
		{
			--State.InventoryCount;
			if (State.InventoryCount <= 0)
			{
				State.InventoryCount = 0;
				State.ActivePhotoIndex = -1;
			}
			else if (State.ActivePhotoIndex >= State.InventoryCount)
			{
				State.ActivePhotoIndex = State.InventoryCount - 1;
			}
		}
		ApplySyncActiveSlot(State, NextActiveSlot);
		ApplySetPhotoHeld(State, false);
		State.PlacementStatus.clear();
		State.bPlacementBlockedBySafety = false;
	}
}
