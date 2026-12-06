#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoGameplayState.h"

#include <iostream>

namespace
{
bool Check(bool bPassed, const char* Message)
{
	if (!bPassed)
		std::cerr << "[FAIL] " << Message << '\n';
	return bPassed;
}
}

int main()
{
	bool bPassed = true;

	// Slice 1: Instant photo capture with existing inventory (>= 1 photo) immediately selects the newest slot
	{
		PhotoGameplayState::FPhotoStateSnapshot State;
		PhotoGameplayState::ApplyAddPhoto(State, {2, 0, true}, false);
		bPassed &= Check(State.InventoryCount == 1 && State.ActivePhotoIndex == 0,
			"First instant capture from empty inventory must select slot 0");

		const PhotoGameplayState::FPhotoSlotSummary SecondSlot{3, 1, true};
		PhotoGameplayState::ApplyInstantCapture(State, SecondSlot);
		bPassed &= Check(State.InventoryCount == 2 &&
			State.ActivePhotoIndex == 1 &&
			State.ActiveSlot.PieceCount == 3 &&
			State.ActiveSlot.CapturedActorCount == 1 &&
			State.bHasPhoto &&
			!State.bPhotoUsed,
			"Second instant capture must immediately select newest slot 1 and sync its contents");
	}

	// Slice 2: Capture status reflects newly captured slot (pieces / captured actors), not previous active slot
	{
		// 2a. Previous active slot empty -> new slot has pieces -> "Photo captured"
		PhotoGameplayState::FPhotoStateSnapshot State;
		PhotoGameplayState::ApplyInstantCapture(State, {0, 0, true});
		bPassed &= Check(State.ActivePhotoIndex == 0 &&
			State.CaptureStatus == "Photo captured (no geometry)",
			"Empty first instant capture must report 'Photo captured (no geometry)'");

		PhotoGameplayState::ApplyInstantCapture(State, {2, 0, true});
		bPassed &= Check(State.ActivePhotoIndex == 1 &&
			State.CaptureStatus == "Photo captured",
			"Instant capture with pieces after empty active slot must report 'Photo captured'");

		// 2b. Previous active slot has geometry -> new slot is empty -> "Photo captured (no geometry)"
		PhotoGameplayState::ApplyInstantCapture(State, {0, 0, true});
		bPassed &= Check(State.ActivePhotoIndex == 2 &&
			State.CaptureStatus == "Photo captured (no geometry)",
			"Empty instant capture after non-empty active slot must report 'Photo captured (no geometry)'");

		// 2c. Previous active slot empty -> new slot has only captured actors (0 pieces, 1 actor) -> "Photo captured"
		PhotoGameplayState::ApplyInstantCapture(State, {0, 1, true});
		bPassed &= Check(State.ActivePhotoIndex == 3 &&
			State.CaptureStatus == "Photo captured",
			"Instant capture with captured actors and 0 pieces must report 'Photo captured'");
	}

	// Slice 3: SetPhotoHeld / SyncActiveSlot / camera mode vs hold-to-place transitions
	{
		// 3a. Instant capture preserves camera mode (unheld), clears stale placement state, and allows immediate hold of newest slot
		PhotoGameplayState::FPhotoStateSnapshot State;
		PhotoGameplayState::ApplyAddPhoto(State, {1, 0, true}, true);
		bPassed &= Check(State.ActivePhotoIndex == 0 && State.IsPhotoHeld() &&
			State.HoldState == PhotoGameplayState::EPhotoHoldState::Ready &&
			State.HeldState == EHeldObjectState::Photo,
			"ApplyAddPhoto(..., bHoldAfterAdd=true) must select slot 0 and enter Ready/Photo held state");

		// Simulate putting photo away and leaving stale roll/status before instant capture
		PhotoGameplayState::ApplySetPhotoHeld(State, false);
		State.PhotoRollAngle = 15.0f;
		State.AimBlendAlpha = 0.5f;
		State.bPlaceHolding = true;
		State.PlaceHoldTime = 0.2f;
		State.PlacementStatus = "Old placement status";

		const PhotoGameplayState::FPhotoSlotSummary CapturedSlot{4, 2, true};
		PhotoGameplayState::ApplyInstantCapture(State, CapturedSlot);
		bPassed &= Check(State.ActivePhotoIndex == 1 &&
			!State.IsPhotoHeld() &&
			!State.IsPhotoAiming() &&
			State.HoldState == PhotoGameplayState::EPhotoHoldState::None &&
			State.HeldState == EHeldObjectState::None &&
			!State.bPlaceHolding &&
			State.PlaceHoldTime == 0.0f &&
			State.PhotoRollAngle == 0.0f &&
			State.AimBlendAlpha == 0.0f &&
			State.PlacementStatus.empty() &&
			State.CaptureStatus == "Photo captured",
			"Instant capture must stay unheld in camera mode with clean placement state and newest active slot");

		const bool bRebuilt = PhotoGameplayState::ApplySetPhotoHeld(State, true);
		bPassed &= Check(bRebuilt &&
			State.IsPhotoHeld() &&
			State.HoldState == PhotoGameplayState::EPhotoHoldState::Ready &&
			State.HeldState == EHeldObjectState::Photo &&
			!State.bPhotoPreviewDirty &&
			State.ActivePhotoIndex == 1 &&
			State.ActiveSlot.PieceCount == 4 &&
			State.ActiveSlot.CapturedActorCount == 2,
			"Pressing Q/RMB after instant capture must immediately hold the newly captured slot 1");

		// 3b. Holding an item blocks SetPhotoHeld(true) but still updates active slot cleanly
		PhotoGameplayState::FPhotoStateSnapshot ItemState;
		ItemState.HeldState = EHeldObjectState::Item;
		ItemState.bHasHeldItem = true;
		PhotoGameplayState::ApplyAddPhoto(ItemState, {2, 1, true}, true);
		bPassed &= Check(ItemState.ActivePhotoIndex == 0 &&
			ItemState.bHasPhoto &&
			!ItemState.bPhotoUsed &&
			!ItemState.IsPhotoHeld() &&
			ItemState.HeldState == EHeldObjectState::Item,
			"Held item must prevent SetPhotoHeld(true) while still selecting the newly added slot");

		// 3c. Syncing invalid/empty slot after placing last photo clears active photo and blocks holding
		PhotoGameplayState::FPhotoStateSnapshot EmptyState;
		EmptyState.InventoryCount = 0;
		EmptyState.ActivePhotoIndex = -1;
		PhotoGameplayState::ApplySyncActiveSlot(EmptyState, nullptr);
		const bool bHeldEmpty = PhotoGameplayState::ApplySetPhotoHeld(EmptyState, true);
		bPassed &= Check(!bHeldEmpty &&
			!EmptyState.bHasPhoto &&
			EmptyState.bPhotoUsed &&
			EmptyState.ActiveSlot.PieceCount == 0 &&
			EmptyState.ActiveSlot.CapturedActorCount == 0 &&
			!EmptyState.IsPhotoHeld() &&
			EmptyState.HeldState == EHeldObjectState::None,
			"Syncing invalid slot must clear photo state and refuse SetPhotoHeld(true)");
	}

	return bPassed ? 0 : 1;
}
