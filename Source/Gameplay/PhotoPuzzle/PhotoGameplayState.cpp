#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoGameplayState.h"

namespace PhotoGameplayState
{
	FString ComputeInstantCaptureStatus(const FPhotoSlotSummary& Slot)
	{
		return (Slot.PieceCount <= 0 && Slot.CapturedActorCount <= 0)
			? "Photo captured (no geometry)"
			: "Photo captured";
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
		if (bInHeld && (!State.bHasPhoto || State.bPhotoUsed || State.HeldState == EHeldObjectState::Item))
			return false;

		State.PlacementStatus.clear();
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

	void ApplyInstantCapture(FPhotoStateSnapshot& State, const FPhotoSlotSummary& NewSlot)
	{
		ApplyAddPhoto(State, NewSlot, false);
		State.CaptureStatus = ComputeInstantCaptureStatus(State.ActiveSlot);
	}
}
