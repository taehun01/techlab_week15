#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoGameplayState.h"
#include "Gameplay/PhotoPuzzle/PhotoPlacementSafety.h"
#include "Gameplay/PhotoPuzzle/PhotoCuttableComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/Actor/StaticMeshActor.h"
#include "Physics/BodySetup.h"
#include "Physics/PhysicsSystem.h"
#include "Render/GeometryGenerator.h"
#include "Render/StaticMeshClipping.h"

#include <cmath>
#include <iostream>

namespace
{
bool Check(bool bPassed, const char* Message)
{
	if (!bPassed)
		std::cerr << "[FAIL] " << Message << '\n';
	return bPassed;
}

FStaticMeshData MakeBoxMeshData(const FVector& HalfExtent)
{
	TUniquePtr<FStaticMeshData> Cube = FGeometryGenerator::CreateCube(100.0f, FVector4(1, 1, 1, 1));
	const FVector Scale(HalfExtent.X / 50.0f, HalfExtent.Y / 50.0f, HalfExtent.Z / 50.0f);
	for (FVertex& V : Cube->Vertices)
		V.Position = V.Position * Scale;
	Cube->AABB = {-HalfExtent, HalfExtent};
	Cube->MaterialSlots.Add({"Shell"});
	Cube->Sections.Add({0, static_cast<uint32>(Cube->Indices.Num()), 0});
	return std::move(*Cube);
}

AStaticMeshActor* SpawnBoxActor(UWorld& World, const FVector& Center, const FVector& HalfExtent,
	TArray<TUniquePtr<UStaticMesh>>& OwnedMeshes)
{
	const FTransform Transform(FQuat::Identity(), Center);
	auto* Actor = World.SpawnActor<AStaticMeshActor>(NAME_None, &Transform);
	if (!Actor)
		return nullptr;
	UStaticMeshComponent* MeshComp = Actor->GetStaticMeshComponent();
	if (!MeshComp)
		return nullptr;
	MeshComp->SetMobility(EComponentMobility::Static);
	TUniquePtr<UStaticMesh> Mesh = PhotoCuttable::CreatePhotoMesh(Actor, MakeBoxMeshData(HalfExtent), {});
	if (!Mesh)
		return nullptr;
	Mesh->UseRuntimeTriangleMeshCollision();
	if (!MeshComp->TrySetStaticMeshWithCollision(Mesh.get(), FName("BlockAll")))
		return nullptr;
	OwnedMeshes.Add(std::move(Mesh));
	return Actor;
}

struct FStagedTestPiece
{
	TUniquePtr<AActor> Actor;
	UPhotoCuttableComponent* Cuttable = nullptr;
	TUniquePtr<UStaticMesh> Mesh;
	UStaticMeshComponent* StagedComp = nullptr;

	void Reset()
	{
		if (Cuttable && StagedComp)
			Cuttable->CancelStagedPhotoMesh(StagedComp);
		StagedComp = nullptr;
		Cuttable = nullptr;
		Actor.reset();
		Mesh.reset();
	}

	~FStagedTestPiece()
	{
		Reset();
	}
};

bool StagePieceBox(UWorld& World, const FVector& Center, const FVector& HalfExtent, FStagedTestPiece& OutPiece)
{
	const FTransform Transform(FQuat::Identity(), Center);
	OutPiece.Actor = World.CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &Transform);
	auto* StaticActor = Cast<AStaticMeshActor>(OutPiece.Actor.get());
	OutPiece.Cuttable = StaticActor
		? Cast<UPhotoCuttableComponent>(StaticActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, false))
		: nullptr;
	if (!StaticActor || !OutPiece.Cuttable)
		return false;
	OutPiece.Mesh = PhotoCuttable::CreatePhotoMesh(StaticActor, MakeBoxMeshData(HalfExtent), {});
	if (!OutPiece.Mesh)
		return false;
	OutPiece.StagedComp = OutPiece.Cuttable->StagePhotoMesh(*OutPiece.Mesh, FTransform::Identity);
	return OutPiece.StagedComp != nullptr;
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
		// 2a. The new photo has geometry after an empty first capture.
		PhotoGameplayState::FPhotoStateSnapshot State;
		PhotoGameplayState::ApplyInstantCapture(State, {0, 0, true});
		bPassed &= Check(State.ActivePhotoIndex == 0 &&
			State.CaptureStatus == "사진을 촬영했습니다. 담긴 촬영 대상이 없습니다.",
			"Empty first instant capture must report that the photo has no captured targets");

		PhotoGameplayState::ApplyInstantCapture(State, {2, 0, true});
		bPassed &= Check(State.ActivePhotoIndex == 1 &&
			State.CaptureStatus == "사진을 촬영했습니다.",
			"Instant capture with pieces after an empty slot must report success");

		// 2b. The new photo is empty after capturing geometry.
		PhotoGameplayState::ApplyInstantCapture(State, {0, 0, true});
		bPassed &= Check(State.ActivePhotoIndex == 2 &&
			State.CaptureStatus == "사진을 촬영했습니다. 담긴 촬영 대상이 없습니다.",
			"Empty instant capture after a non-empty slot must report that no targets were captured");

		// 2c. The new photo contains an actor and no mesh pieces.
		PhotoGameplayState::ApplyInstantCapture(State, {0, 1, true});
		bPassed &= Check(State.ActivePhotoIndex == 3 &&
			State.CaptureStatus == "사진을 촬영했습니다.",
			"Instant capture with captured actors and no pieces must report success");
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
		PhotoGameplayState::ApplySetCameraMode(State, true);
		State.PhotoRollAngle = 15.0f;
		State.AimBlendAlpha = 0.5f;
		State.bPlaceHolding = true;
		State.PlaceHoldTime = 0.2f;
		State.bCapturePending = true;
		State.PlacementStatus = "Old placement status";

		const PhotoGameplayState::FPhotoSlotSummary CapturedSlot{4, 2, true};
		PhotoGameplayState::ApplyInstantCapture(State, CapturedSlot);
		bPassed &= Check(State.ActivePhotoIndex == 1 &&
			!State.IsPhotoHeld() &&
			!State.IsPhotoAiming() &&
			State.HoldState == PhotoGameplayState::EPhotoHoldState::None &&
			State.HeldState == EHeldObjectState::Camera &&
			!State.bCapturePending &&
			!State.bPlaceHolding &&
			State.PlaceHoldTime == 0.0f &&
			State.PhotoRollAngle == 0.0f &&
			State.AimBlendAlpha == 0.0f &&
			State.PlacementStatus.empty() &&
			State.CaptureStatus == "사진을 촬영했습니다.",
			"Instant capture must stay unheld in camera mode with clean placement state and newest active slot");

		PhotoGameplayState::ApplySetCameraMode(State, false);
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

	// Camera and photo input contracts shared with the player controller.
	{
		using namespace PhotoGameplayState;
		using EAction = EPhotoInputAction;
		FPhotoStateSnapshot State;
		bPassed &= Check(ResolvePhotoInput(EKeyCode::F, State, 2, false) == EAction::ToggleCamera &&
			ResolvePhotoInput(EKeyCode::LButton, State, 2, false) == EAction::None &&
			ResolvePhotoInput(EKeyCode::H, State, 2, false) == EAction::None,
			"F must enter camera mode while the empty-handed LMB and H do not operate the camera");

		const FPhotoSlotSummary Slot{2, 1, true};
		ApplyAddPhoto(State, Slot, true);
		ApplyAddPhoto(State, Slot, true);
		bPassed &= Check(ResolvePhotoInput(EKeyCode::LButton, State, 2, false) == EAction::AimPhoto &&
			ResolvePhotoInput(EKeyCode::RButton, State, 2, false) == EAction::ToggleHeldPhoto,
			"LMB must aim a ready photo and RMB must lower it");
		State.HoldState = EPhotoHoldState::Aiming;
		State.bPlaceHolding = true;
		State.PlaceHoldTime = 0.3f;
		State.PhotoRollAngle = 45.0f;
		bPassed &= Check(ResolvePhotoInput(EKeyCode::LButton, State, 2, false) == EAction::StartPlacement &&
			ResolvePhotoInput(EKeyCode::RButton, State, 2, false) == EAction::CancelAim &&
			ResolvePhotoInput(EKeyCode::Q, State, 2, false) == EAction::CyclePhoto,
			"Aiming must route LMB to placement, RMB to cancel aim, and Q to cycle");
		ApplyCyclePhotoSelection(State);
		bPassed &= Check(State.ActivePhotoIndex == 0 && State.IsPhotoAiming() &&
			!State.bPlaceHolding && State.PlaceHoldTime == 0.0f && State.PhotoRollAngle == 0.0f,
			"Q must wrap to the first photo and require a fresh placement hold");

		State.bPlaceHolding = true;
		State.PlaceHoldTime = 0.2f;
		bPassed &= Check(ResolvePhotoInput(EKeyCode::F, State, 2, false) == EAction::ToggleCamera &&
			ApplySetCameraMode(State, true) && State.HeldState == EHeldObjectState::Camera &&
			!State.bCameraAiming && !State.IsPhotoHeld() && !State.bPlaceHolding &&
			State.PlaceHoldTime == 0.0f && State.InventoryCount == 2,
			"F from photo aim must hold the camera with the viewfinder closed and clear placement");
		ApplySetPhotoHeld(State, true);
		bPassed &= Check(!State.IsPhotoHeld() && State.HeldState == EHeldObjectState::Camera &&
			ResolvePhotoInput(EKeyCode::Q, State, 2, false) == EAction::None &&
			ResolvePhotoInput(EKeyCode::H, State, 2, false) == EAction::ToggleAspect &&
			ResolvePhotoInput(EKeyCode::RButton, State, 2, false) == EAction::ToggleCameraAim &&
			ResolvePhotoInput(EKeyCode::F, State, 2, false) == EAction::ToggleCamera,
			"Camera mode must reserve H for aspect, ignore Q, and route RMB to the viewfinder");
		ApplyToggleCameraAim(State);
		bPassed &= Check(State.bCameraAiming && State.HeldState == EHeldObjectState::Camera,
			"RMB must bring up the viewfinder without changing the held object");
		ApplyToggleCameraAim(State);
		bPassed &= Check(!State.bCameraAiming && State.HeldState == EHeldObjectState::Camera,
			"A second RMB press must close the viewfinder while keeping the camera held");
		bPassed &= Check(ResolvePhotoInput(EKeyCode::LButton, State, 0, false) == EAction::ShowEmptyFilm &&
			ResolvePhotoInput(EKeyCode::LButton, State, -1, false) == EAction::Capture &&
			ResolvePhotoInput(EKeyCode::LButton, State, 1, false) == EAction::Capture &&
			ResolvePhotoInput(EKeyCode::LButton, State, 1, true) == EAction::None,
			"LMB must block empty film and shutter animation while allowing positive or unlimited film");

		State.bCapturePending = true;
		bPassed &= Check(ResolvePhotoInput(EKeyCode::LButton, State, 1, false) == EAction::None &&
			ResolvePhotoInput(EKeyCode::H, State, 1, false) == EAction::None &&
			ResolvePhotoInput(EKeyCode::RButton, State, 1, false) == EAction::ToggleCameraAim,
			"A pending capture must block repeated shutter and aspect input and still allow viewfinder input");
		ApplyToggleCameraAim(State);
		ApplyResetPhotoInput(State);
		bPassed &= Check(State.HeldState == EHeldObjectState::None && !State.bCameraAiming && !State.bCapturePending &&
			State.InventoryCount == 2 && State.ActivePhotoIndex == 0 &&
			ResolvePhotoInput(EKeyCode::Q, State, 1, false) == EAction::CyclePhoto,
			"Pause or rewind must cancel camera input and leave the selected inventory slot available");

		ApplySetPhotoHeld(State, true);
		State.HoldState = EPhotoHoldState::Aiming;
		State.bPlaceHolding = true;
		State.PlaceHoldTime = 0.4f;
		ApplyResetPhotoInput(State);
		bPassed &= Check(State.IsPhotoAiming() && !State.bPlaceHolding && State.PlaceHoldTime == 0.0f,
			"Pause or rewind must clear a placement hold while preserving the current photo state");
		State.HoldState = EPhotoHoldState::None;
		State.HeldState = EHeldObjectState::Item;
		bPassed &= Check(ResolvePhotoInput(EKeyCode::F, State, 2, false) == EAction::None &&
			!ApplySetCameraMode(State, true) && State.HeldState == EHeldObjectState::Item,
			"Holding a world item must prevent camera mode");
		ApplyUpdatePlacementSafety(State, false);
		bPassed &= Check(State.bPlacementBlockedBySafety &&
			State.PlacementStatus == "안전하게 설 공간이 없어 사진을 배치할 수 없습니다.",
			"A blocked placement without a custom reason must give the Korean safety message");
	}

	// Slice 4 (Ticket 03 - Slice 1): Upward push-out when placing a floor/platform piece overlapping player's feet
	{
		FPhysicsSystem PhysicsSystem;
		bPassed &= Check(PhysicsSystem.Init(), "FPhysicsSystem::Init must succeed for placement safety tests");

		UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PlacementUpwardTestWorld"), &PhysicsSystem);
		bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
			"Headless UWorld::CreateWorld must initialize physics scene for upward placement safety test");
		if (World && World->GetPhysicsScene())
		{
			World->SetPreviewPhysicsEnabled(true);
			TArray<TUniquePtr<UStaticMesh>> OwnedMeshes;
			// Existing ground floor: Z in [-50, 0], high ceiling at Z in [300, 350]
			bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, -25.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
				"Ground floor actor must spawn with collision");
			bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, 325.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
				"High ceiling actor must spawn with collision");

			// Place a 30cm thick floor platform at Z in [0, 30] overlapping player's feet (player center at Z = 100.8, HalfHeight = 100)
			FStagedTestPiece Platform;
			bPassed &= Check(StagePieceBox(*World, FVector(0.0f, 0.0f, 15.0f), FVector(200.0f, 200.0f, 15.0f), Platform),
				"Staged platform piece must cook detached collision");

			if (Platform.StagedComp)
			{
				const FBodyInstance* Incoming[1] = { &Platform.StagedComp->GetBodyInstance() };
				PhotoPlacementSafety::FPlayerCapsuleParams Capsule;
				Capsule.Center = FVector(0.0f, 0.0f, 100.8f);
				Capsule.Radius = 35.0f;
				Capsule.HalfHeight = 100.0f;

				const PhotoPlacementSafety::FPlacementEscapeResult Result =
					PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming);

				bPassed &= Check(Result.Status == PhotoPlacementSafety::EPlacementEscapeStatus::PushedOut,
					"Floor piece overlapping player feet must resolve to PushedOut");
				bPassed &= Check(std::abs(Result.SafeLocation.X) < 1e-2f && std::abs(Result.SafeLocation.Y) < 1e-2f,
					"Floor push-out must move upward without unnecessary horizontal shift");
				bPassed &= Check(Result.SafeLocation.Z >= 130.0f && Result.SafeLocation.Z <= 132.0f,
					"Floor push-out must place capsule bottom cleanly above platform top (Z=30 + HalfHeight=100 + clearance)");
				bPassed &= Check(!PhotoPlacementSafety::DoesCapsuleOverlapBodies(
						Result.SafeLocation, Capsule.Radius, Capsule.HalfHeight, Incoming) &&
					!PhotoPlacementSafety::DoesCapsuleOverlapWorld(
						*World, Result.SafeLocation, Capsule.Radius - 0.05f, Capsule.HalfHeight - 0.05f, nullptr, {}),
					"Upward safe location must be collision-free against both staged piece and world");
			}

			Platform.Reset();
			OwnedMeshes.Reset();
			World->DestroyWorld();
		}
		PhysicsSystem.Shutdown();
	}

	// Slice 5 (Ticket 03 - Slice 2): Horizontal push-out when placing a wall/pillar overlapping player's torso
	{
		FPhysicsSystem PhysicsSystem;
		bPassed &= Check(PhysicsSystem.Init(), "FPhysicsSystem::Init must succeed for horizontal placement safety tests");

		UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PlacementHorizontalTestWorld"), &PhysicsSystem);
		bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
			"Headless UWorld::CreateWorld must initialize physics scene for horizontal safety test");
		if (World && World->GetPhysicsScene())
		{
			World->SetPreviewPhysicsEnabled(true);
			TArray<TUniquePtr<UStaticMesh>> OwnedMeshes;
			bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, -25.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
				"Ground floor actor must spawn for horizontal test");
			bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, 325.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
				"Ceiling actor must spawn for horizontal test");

			// 5a. Asymmetric wall: X in [-10, 40], Y in [-200, 200], Z in [0, 250] -> shortest horizontal escape is -X (~ -45.8)
			{
				FStagedTestPiece Wall;
				bPassed &= Check(StagePieceBox(*World, FVector(15.0f, 0.0f, 125.0f), FVector(25.0f, 200.0f, 125.0f), Wall),
					"Staged wall piece must cook detached collision");
				if (Wall.StagedComp)
				{
					const FBodyInstance* Incoming[1] = { &Wall.StagedComp->GetBodyInstance() };
					PhotoPlacementSafety::FPlayerCapsuleParams Capsule;
					Capsule.Center = FVector(0.0f, 0.0f, 100.8f);
					Capsule.Radius = 35.0f;
					Capsule.HalfHeight = 100.0f;

					const PhotoPlacementSafety::FPlacementEscapeResult Result =
						PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming);

					bPassed &= Check(Result.Status == PhotoPlacementSafety::EPlacementEscapeStatus::PushedOut,
						"Wall piece overlapping player torso must resolve to PushedOut");
					bPassed &= Check(Result.SafeLocation.X <= -45.0f && Result.SafeLocation.X >= -47.0f &&
						std::abs(Result.SafeLocation.Y) < 1.0f &&
						std::abs(Result.SafeLocation.Z - 100.8f) < 1e-2f,
						"Wall push-out must choose minimum-displacement horizontal -X escape (~ -45.8)");
					bPassed &= Check(!PhotoPlacementSafety::DoesCapsuleOverlapBodies(
							Result.SafeLocation, Capsule.Radius, Capsule.HalfHeight, Incoming) &&
						!PhotoPlacementSafety::DoesCapsuleOverlapWorld(
							*World, Result.SafeLocation, Capsule.Radius - 0.05f, Capsule.HalfHeight - 0.05f, nullptr, {}),
						"Horizontal safe location must be collision-free");
				}
			}

			// 5b. -X side blocked by an existing world wall at X in [-100, -50] -> must push to +X (~ +75.8)
			bPassed &= Check(SpawnBoxActor(*World, FVector(-75.0f, 0.0f, 125.0f), FVector(25.0f, 300.0f, 125.0f), OwnedMeshes) != nullptr,
				"Existing -X blocking wall must spawn");
			{
				FStagedTestPiece Wall;
				bPassed &= Check(StagePieceBox(*World, FVector(15.0f, 0.0f, 125.0f), FVector(25.0f, 200.0f, 125.0f), Wall),
					"Staged wall piece must cook detached collision for fallback +X test");
				if (Wall.StagedComp)
				{
					const FBodyInstance* Incoming[1] = { &Wall.StagedComp->GetBodyInstance() };
					PhotoPlacementSafety::FPlayerCapsuleParams Capsule;
					Capsule.Center = FVector(0.0f, 0.0f, 100.8f);
					Capsule.Radius = 35.0f;
					Capsule.HalfHeight = 100.0f;

					const PhotoPlacementSafety::FPlacementEscapeResult Result =
						PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming);

					bPassed &= Check(Result.Status == PhotoPlacementSafety::EPlacementEscapeStatus::PushedOut,
						"Wall push-out with -X blocked must still resolve to PushedOut via +X");
					bPassed &= Check(Result.SafeLocation.X >= 75.0f && Result.SafeLocation.X <= 77.0f &&
						std::abs(Result.SafeLocation.Y) < 1.0f &&
						std::abs(Result.SafeLocation.Z - 100.8f) < 1e-2f,
						"Wall push-out with -X blocked must push to +X (~ +75.8)");
				}
			}

			OwnedMeshes.Reset();
			World->DestroyWorld();
		}
		PhysicsSystem.Shutdown();
	}

	// Slice 6 (Ticket 03 - Slice 3): No-safe-space atomic block, thin-wall non-teleport, and cut-target exclusion
	{
		FPhysicsSystem PhysicsSystem;
		bPassed &= Check(PhysicsSystem.Init(), "FPhysicsSystem::Init must succeed for tight-space block tests");

		// 6a. Tight enclosed chamber: ceiling + 4 surrounding walls block all upward and horizontal escape candidates
		{
			UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PlacementTightBlockWorld"), &PhysicsSystem);
			bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
				"Headless UWorld::CreateWorld must initialize physics scene for tight-space block test");
			if (World && World->GetPhysicsScene())
			{
				World->SetPreviewPhysicsEnabled(true);
				TArray<TUniquePtr<UStaticMesh>> OwnedMeshes;
				// Floor Z in [-50, 0], Low ceiling Z in [215, 265] (player head is at 200.8)
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, -25.0f), FVector(500.0f, 500.0f, 25.0f), OwnedMeshes) != nullptr,
					"Chamber floor must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, 240.0f), FVector(500.0f, 500.0f, 25.0f), OwnedMeshes) != nullptr,
					"Chamber low ceiling must spawn");
				// 4 tight walls at +-55cm (inner face at +-45cm, player radius is 35cm -> only 10cm clearance each side)
				bPassed &= Check(SpawnBoxActor(*World, FVector(55.0f, 0.0f, 100.0f), FVector(10.0f, 200.0f, 120.0f), OwnedMeshes) != nullptr,
					"Chamber +X wall must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(-55.0f, 0.0f, 100.0f), FVector(10.0f, 200.0f, 120.0f), OwnedMeshes) != nullptr,
					"Chamber -X wall must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 55.0f, 100.0f), FVector(200.0f, 10.0f, 120.0f), OwnedMeshes) != nullptr,
					"Chamber +Y wall must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, -55.0f, 100.0f), FVector(200.0f, 10.0f, 120.0f), OwnedMeshes) != nullptr,
					"Chamber -Y wall must spawn");

				FStagedTestPiece Platform;
				bPassed &= Check(StagePieceBox(*World, FVector(0.0f, 0.0f, 15.0f), FVector(40.0f, 40.0f, 15.0f), Platform),
					"Staged platform piece in tight chamber must cook detached collision");
				if (Platform.StagedComp)
				{
					const FBodyInstance* Incoming[1] = { &Platform.StagedComp->GetBodyInstance() };
					PhotoPlacementSafety::FPlayerCapsuleParams Capsule;
					Capsule.Center = FVector(0.0f, 0.0f, 100.8f);
					Capsule.Radius = 35.0f;
					Capsule.HalfHeight = 100.0f;

					const PhotoPlacementSafety::FPlacementEscapeResult Result =
						PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming);

					bPassed &= Check(Result.Status == PhotoPlacementSafety::EPlacementEscapeStatus::Blocked &&
						!Result.IsAllowed() &&
						!Result.BlockedReason.empty() &&
						std::abs(Result.SafeLocation.X - Capsule.Center.X) < 1e-3f &&
						std::abs(Result.SafeLocation.Y - Capsule.Center.Y) < 1e-3f &&
						std::abs(Result.SafeLocation.Z - Capsule.Center.Z) < 1e-3f,
						"Tight enclosed chamber with no safe upward or horizontal escape must return Blocked with reason");
				}

				Platform.Reset();
				OwnedMeshes.Reset();
				World->DestroyWorld();
			}
		}

		// 6b. Thin existing wall on +X must block teleporting across to empty space beyond wide piece
		{
			UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PlacementThinWallWorld"), &PhysicsSystem);
			bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
				"Headless UWorld::CreateWorld must initialize physics scene for thin-wall test");
			if (World && World->GetPhysicsScene())
			{
				World->SetPreviewPhysicsEnabled(true);
				TArray<TUniquePtr<UStaticMesh>> OwnedMeshes;
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, -25.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
					"Thin-wall test floor must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, 240.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
					"Thin-wall test low ceiling must spawn");
				// Thin wall at X in [45, 55], plus enclosing walls on -X, +Y, -Y
				bPassed &= Check(SpawnBoxActor(*World, FVector(50.0f, 0.0f, 100.0f), FVector(5.0f, 300.0f, 120.0f), OwnedMeshes) != nullptr,
					"Thin +X wall must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(-55.0f, 0.0f, 100.0f), FVector(10.0f, 300.0f, 120.0f), OwnedMeshes) != nullptr,
					"Blocking -X wall must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 55.0f, 100.0f), FVector(300.0f, 10.0f, 120.0f), OwnedMeshes) != nullptr,
					"Blocking +Y wall must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, -55.0f, 100.0f), FVector(300.0f, 10.0f, 120.0f), OwnedMeshes) != nullptr,
					"Blocking -Y wall must spawn");

				// Wide wall piece X in [-10, 120]: beyond X=120 is empty, but thin wall at X=45..55 is in the way
				FStagedTestPiece WideWall;
				bPassed &= Check(StagePieceBox(*World, FVector(55.0f, 0.0f, 100.0f), FVector(65.0f, 40.0f, 100.0f), WideWall),
					"Wide staged wall must cook detached collision");
				if (WideWall.StagedComp)
				{
					const FBodyInstance* Incoming[1] = { &WideWall.StagedComp->GetBodyInstance() };
					PhotoPlacementSafety::FPlayerCapsuleParams Capsule;
					Capsule.Center = FVector(0.0f, 0.0f, 100.8f);
					Capsule.Radius = 35.0f;
					Capsule.HalfHeight = 100.0f;

					const PhotoPlacementSafety::FPlacementEscapeResult Result =
						PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming);

					bPassed &= Check(Result.Status == PhotoPlacementSafety::EPlacementEscapeStatus::Blocked,
						"Thin existing wall must prevent teleporting across it to empty space beyond wide piece");
				}

				WideWall.Reset();
				OwnedMeshes.Reset();
				World->DestroyWorld();
			}
		}

		// 6c. Cut-target exclusion: when blocking +X wall is cut/removed by the placement, +X becomes a valid escape
		{
			UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PlacementCutExclusionWorld"), &PhysicsSystem);
			bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
				"Headless UWorld::CreateWorld must initialize physics scene for cut-target exclusion test");
			if (World && World->GetPhysicsScene())
			{
				World->SetPreviewPhysicsEnabled(true);
				TArray<TUniquePtr<UStaticMesh>> OwnedMeshes;
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, -25.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
					"Cut exclusion floor must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, 240.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
					"Cut exclusion ceiling must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(-55.0f, 0.0f, 100.0f), FVector(10.0f, 300.0f, 120.0f), OwnedMeshes) != nullptr,
					"Uncut -X wall must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 55.0f, 100.0f), FVector(300.0f, 10.0f, 120.0f), OwnedMeshes) != nullptr,
					"Uncut +Y wall must spawn");
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, -55.0f, 100.0f), FVector(300.0f, 10.0f, 120.0f), OwnedMeshes) != nullptr,
					"Uncut -Y wall must spawn");

				AStaticMeshActor* CutWallActor = SpawnBoxActor(*World, FVector(55.0f, 0.0f, 100.0f), FVector(10.0f, 200.0f, 120.0f), OwnedMeshes);
				bPassed &= Check(CutWallActor != nullptr, "Cuttable +X wall must spawn");

				FStagedTestPiece OverlapWall;
				bPassed &= Check(StagePieceBox(*World, FVector(5.0f, 0.0f, 100.0f), FVector(15.0f, 200.0f, 100.0f), OverlapWall),
					"Overlap piece must cook detached collision");

				if (CutWallActor && OverlapWall.StagedComp)
				{
					const FBodyInstance* Incoming[1] = { &OverlapWall.StagedComp->GetBodyInstance() };
					const UPrimitiveComponent* IgnoredComps[1] = { CutWallActor->GetStaticMeshComponent() };
					PhotoPlacementSafety::FPlayerCapsuleParams Capsule;
					Capsule.Center = FVector(0.0f, 0.0f, 100.8f);
					Capsule.Radius = 35.0f;
					Capsule.HalfHeight = 100.0f;

					const PhotoPlacementSafety::FPlacementEscapeResult Result =
						PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming, {}, IgnoredComps);

					bPassed &= Check(Result.Status == PhotoPlacementSafety::EPlacementEscapeStatus::PushedOut &&
						Result.SafeLocation.X >= 55.0f,
						"Excluding cut/removed +X wall must allow horizontal escape into newly cleared +X space");
				}

				OverlapWall.Reset();
				OwnedMeshes.Reset();
				World->DestroyWorld();
			}
		}

		PhysicsSystem.Shutdown();
	}

	// Slice 7 (Ticket 03 - Slice 4): Movable convex piece push-out, low-ceiling horizontal fallback,
	// atomic block photo-state preservation, and pre-push rewind state consistency
	{
		// 7a. Atomic block preserves photo inventory/slot/hold state and sets PlacementStatus; committed placement consumes slot
		{
			PhotoGameplayState::FPhotoStateSnapshot State;
			PhotoGameplayState::ApplyAddPhoto(State, {2, 0, true}, true);
			State.HoldState = PhotoGameplayState::EPhotoHoldState::Aiming;
			State.AimBlendAlpha = 1.0f;

			PhotoGameplayState::ApplyPlacementBlocked(State, "Placement blocked - no safe space for player");
			bPassed &= Check(State.InventoryCount == 1 &&
				State.ActivePhotoIndex == 0 &&
				State.bHasPhoto &&
				!State.bPhotoUsed &&
				State.IsPhotoAiming() &&
				State.bPlacementBlockedBySafety &&
				State.PlacementStatus == "Placement blocked - no safe space for player",
				"Atomic placement block must preserve photo inventory, active slot, and aiming state while reporting reason");

			// Aiming away to a safe spot clears safety-block PlacementStatus, whereas non-safety failure messages stay intact
			PhotoGameplayState::ApplyUpdatePlacementSafety(State, true);
			bPassed &= Check(State.PlacementStatus.empty() && !State.bPlacementBlockedBySafety &&
				State.IsPhotoAiming(),
				"UpdatePlacement safety allowed transition must clear prior safety block status");

			PhotoGameplayState::ApplyUpdatePlacementSafety(State, false, "Placement blocked - no safe space for player");
			bPassed &= Check(State.bPlacementBlockedBySafety &&
				State.PlacementStatus == "Placement blocked - no safe space for player",
				"UpdatePlacement safety blocked transition must set blocked status and flag");

			State.PlacementStatus = "Placement failed - photo kept";
			State.bPlacementBlockedBySafety = false;
			PhotoGameplayState::ApplyUpdatePlacementSafety(State, true);
			bPassed &= Check(State.PlacementStatus == "Placement failed - photo kept" && !State.bPlacementBlockedBySafety,
				"UpdatePlacement safety allowed transition must preserve non-safety placement failure message");

			// Multi-slot ApplyPlacementCommitted advances to remaining slot cleanly, then last slot clears active photo
			PhotoGameplayState::FPhotoStateSnapshot MultiState;
			const PhotoGameplayState::FPhotoSlotSummary FirstSlot{2, 0, true};
			const PhotoGameplayState::FPhotoSlotSummary SecondSlot{3, 1, false};
			PhotoGameplayState::ApplyAddPhoto(MultiState, FirstSlot, true);
			PhotoGameplayState::ApplyAddPhoto(MultiState, SecondSlot, true);
			MultiState.ActivePhotoIndex = 0;
			MultiState.HoldState = PhotoGameplayState::EPhotoHoldState::Aiming;
			PhotoGameplayState::ApplyPlacementBlocked(MultiState, "Placement blocked - no safe space for player");
			PhotoGameplayState::ApplyPlacementCommitted(MultiState, &SecondSlot);
			bPassed &= Check(MultiState.InventoryCount == 1 &&
				MultiState.ActivePhotoIndex == 0 &&
				MultiState.bHasPhoto &&
				!MultiState.bPhotoUsed &&
				MultiState.ActiveSlot.PieceCount == 3 &&
				MultiState.ActiveSlot.CapturedActorCount == 1 &&
				!MultiState.IsPhotoHeld() &&
				MultiState.HeldState == EHeldObjectState::None &&
				!MultiState.bPlacementBlockedBySafety &&
				MultiState.PlacementStatus.empty(),
				"Committed placement with remaining photo must update inventory count, select next slot, and clear hold/block state");

			PhotoGameplayState::ApplyPlacementCommitted(State, nullptr);
			bPassed &= Check(State.InventoryCount == 0 &&
				State.ActivePhotoIndex == -1 &&
				!State.bHasPhoto &&
				State.bPhotoUsed &&
				!State.IsPhotoHeld() &&
				State.HeldState == EHeldObjectState::None &&
				!State.bPlacementBlockedBySafety &&
				State.PlacementStatus.empty(),
				"Committed placement of last photo must consume inventory slot, clear hold state, and clear PlacementStatus");
		}

		// 7b. Low ceiling blocks upward push-out -> floor overlap falls back to horizontal push-out;
		//     Movable convex-hull piece overlap pushes horizontally; pre-push rewind restores character + world
		FPhysicsSystem PhysicsSystem;
		bPassed &= Check(PhysicsSystem.Init(), "FPhysicsSystem::Init must succeed for Slice 7 tests");
		UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PlacementRewindContractWorld"), &PhysicsSystem);
		bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
			"Headless UWorld::CreateWorld must initialize physics scene for Slice 7");
		if (World && World->GetPhysicsScene())
		{
			World->SetPreviewPhysicsEnabled(true);
			TArray<TUniquePtr<UStaticMesh>> OwnedMeshes;
			bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, -25.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
				"Slice 7 floor must spawn");
			bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, 240.0f), FVector(1000.0f, 1000.0f, 25.0f), OwnedMeshes) != nullptr,
				"Slice 7 low ceiling must spawn");

			// Low ceiling blocks upward push-out onto 30cm floor, but horizontal space is open -> falls back to horizontal escape
			{
				FStagedTestPiece Platform;
				bPassed &= Check(StagePieceBox(*World, FVector(15.0f, 0.0f, 15.0f), FVector(25.0f, 60.0f, 15.0f), Platform),
					"Slice 7 staged narrow floor must cook");
				if (Platform.StagedComp)
				{
					const FBodyInstance* Incoming[1] = { &Platform.StagedComp->GetBodyInstance() };
					PhotoPlacementSafety::FPlayerCapsuleParams Capsule;
					Capsule.Center = FVector(0.0f, 0.0f, 100.8f);
					Capsule.Radius = 35.0f;
					Capsule.HalfHeight = 100.0f;
					const PhotoPlacementSafety::FPlacementEscapeResult Result =
						PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming);
					bPassed &= Check(Result.Status == PhotoPlacementSafety::EPlacementEscapeStatus::PushedOut &&
						Result.SafeLocation.X <= -45.0f &&
						std::abs(Result.SafeLocation.Z - 100.8f) < 1e-2f,
						"Floor overlap under low ceiling must fall back to horizontal push-out");
				}
			}

			// Movable convex piece + ACharacter + pre-push rewind contract
			{
				// Spawn a dedicated open-air floor at Y = 1600 (outside the [-1000, 1000] low ceiling)
				bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 1600.0f, -25.0f), FVector(500.0f, 500.0f, 25.0f), OwnedMeshes) != nullptr,
					"Open-air floor must spawn for rewind contract test");
				const FVector PrePushLoc(0.0f, 1600.0f, 100.8f);
				const FTransform CharTransform(FQuat::Identity(), PrePushLoc);
				auto* Character = World->SpawnActor<ACharacter>(NAME_None, &CharTransform);
				if (Character && Character->CapsuleComponent)
					Character->CapsuleComponent->CapsuleRadius = 35.0f;
				bPassed &= Check(Character != nullptr && Character->CapsuleComponent != nullptr,
					"Headless ACharacter must spawn with CapsuleComponent");

				// Cuttable pillar at (300, 1600, 100) to verify world cut + undo on rewind
				AStaticMeshActor* CutActor = SpawnBoxActor(*World, FVector(300.0f, 1600.0f, 100.0f), FVector(30.0f, 30.0f, 100.0f), OwnedMeshes);
				UPhotoCuttableComponent* CutComp = CutActor
					? Cast<UPhotoCuttableComponent>(CutActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				bPassed &= Check(CutActor != nullptr && CutComp != nullptr,
					"Cuttable target actor must spawn for rewind contract test");

				if (Character && Character->CapsuleComponent && CutActor && CutComp)
				{
					// Prepare a movable convex-hull floor piece at (0, 1600, 15) overlapping character's feet
					const FTransform PieceTransform(FQuat::Identity(), FVector(0.0f, 1600.0f, 15.0f));
					TUniquePtr<AActor> DeferredPiece = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &PieceTransform);
					auto* PieceActor = Cast<AStaticMeshActor>(DeferredPiece.get());
					UPhotoCuttableComponent* PieceCuttable = PieceActor
						? Cast<UPhotoCuttableComponent>(PieceActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, false))
						: nullptr;
					TUniquePtr<UStaticMesh> PieceMesh = PieceActor
						? PhotoCuttable::CreatePhotoMesh(PieceActor, MakeBoxMeshData(FVector(150.0f, 150.0f, 15.0f)), {})
						: nullptr;
					std::shared_ptr<const FMeshCutSolid> PieceSolid = PieceMesh
						? CreateMeshCutSolidFromClosedConvexMesh(PieceMesh->GetMeshData())
						: nullptr;

					FBodyInstance MovableSettings;
					MovableSettings.SetCollisionProfileName(FName("PhysicsActor"));
					MovableSettings.bSimulatePhysics = false;
					MovableSettings.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;

					UStaticMeshComponent* StagedPieceComp = (PieceCuttable && PieceMesh && PieceSolid)
						? PieceCuttable->StagePhotoMesh(*PieceMesh, FTransform::Identity, &MovableSettings, PieceSolid.get())
						: nullptr;
					bPassed &= Check(StagedPieceComp != nullptr,
						"Movable convex photo piece must stage detached collision");

					// Prepare cut on CutComp
					FFrustumPlanes CutVolume;
					CutVolume.Planes[0] = {FVector(1.0f, 0.0f, 0.0f), -280.0f};
					CutVolume.Planes[1] = {FVector(-1.0f, 0.0f, 0.0f), 320.0f};
					CutVolume.Planes[2] = {FVector(0.0f, 1.0f, 0.0f), -1580.0f};
					CutVolume.Planes[3] = {FVector(0.0f, -1.0f, 0.0f), 1620.0f};
					CutVolume.Planes[4] = {FVector(0.0f, 0.0f, 1.0f), 0.0f};
					CutVolume.Planes[5] = {FVector(0.0f, 0.0f, -1.0f), 200.0f};
					FPhotoCutSubtractionResult CutResult;
					bPassed &= Check(CutComp->SubtractPhotoVolume(CutVolume, CutResult) &&
						CutResult.Status == EMeshSubtractResult::Subtracted &&
						!CutResult.RemainingMesh.Indices.IsEmpty(),
						"Cuttable pillar subtraction must succeed before placement");

					TUniquePtr<UStaticMesh> CutRemnantMesh = PhotoCuttable::CreatePhotoMesh(CutActor, std::move(CutResult.RemainingMesh), {});
					UStaticMeshComponent* StagedCutComp = CutRemnantMesh
						? CutComp->StagePhotoMesh(*CutRemnantMesh, CutActor->GetStaticMeshComponent()->GetTransform())
						: nullptr;
					bPassed &= Check(StagedCutComp != nullptr, "Cut remnant must stage detached collision");

					if (StagedPieceComp && StagedCutComp)
					{
						const FBodyInstance* Incoming[1] = { &StagedPieceComp->GetBodyInstance() };
						const FBodyInstance* Replacements[1] = { &StagedCutComp->GetBodyInstance() };
						const UPrimitiveComponent* Ignored[1] = { CutComp->GetMesh() };

						PhotoPlacementSafety::FPlayerCapsuleParams CapsuleParams;
						CapsuleParams.Center = Character->CapsuleComponent->GetWorldLocation();
						CapsuleParams.Radius = Character->CapsuleComponent->GetScaledCapsuleRadius();
						CapsuleParams.HalfHeight = Character->CapsuleComponent->GetScaledCapsuleHalfHeight();
						CapsuleParams.IgnoreActor = Character;

						// 1) Resolve escape BEFORE committing or moving player
						const PhotoPlacementSafety::FPlacementEscapeResult Escape =
							PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, CapsuleParams, Incoming, Replacements, Ignored);
						bPassed &= Check(Escape.Status == PhotoPlacementSafety::EPlacementEscapeStatus::PushedOut &&
							Escape.SafeLocation.Z >= 130.0f,
							"Movable convex floor piece overlapping character feet must push character upward");

						// 2) Capture pre-push rewind marker BEFORE moving character
						const FVector CapturedBeforeActionLocation = Character->GetActorLocation();
						bPassed &= Check(std::abs(CapturedBeforeActionLocation.X - PrePushLoc.X) < 1e-3f &&
							std::abs(CapturedBeforeActionLocation.Y - PrePushLoc.Y) < 1e-3f &&
							std::abs(CapturedBeforeActionLocation.Z - PrePushLoc.Z) < 1e-3f,
							"Rewind marker captured before push-out must record exact pre-push player location");

						// 3) Commit changes & apply push-out
						bPassed &= Check(StagedPieceComp->GetBodyInstance().AddToScene() &&
							StagedCutComp->GetBodyInstance().AddToScene(),
							"Staged bodies must register in physics scene");
						CutComp->CommitPhotoMesh(StagedCutComp, std::move(CutRemnantMesh), std::move(CutResult.RemainingSolid), true, false);
						PieceCuttable->CommitPhotoMesh(StagedPieceComp, std::move(PieceMesh), std::move(PieceSolid), false, false);
						AActor* SpawnedPieceActor = DeferredPiece.get();
						World->FinishSpawningActor(std::move(DeferredPiece));
						Character->CapsuleComponent->SetWorldLocation(Escape.SafeLocation, false);

						bPassed &= Check(Character->GetActorLocation().Z >= 130.0f &&
							!PhotoPlacementSafety::DoesCapsuleOverlapWorld(
								*World, Character->GetActorLocation(), CapsuleParams.Radius, CapsuleParams.HalfHeight, Character, {}),
							"Post-push character must stand safely above committed movable floor piece");

						// 4) Rewind: undo cut, destroy spawned piece, restore pre-push location
						World->DestroyActor(SpawnedPieceActor);
						CutComp->UndoPhotoCut();
						Character->CapsuleComponent->SetWorldLocation(CapturedBeforeActionLocation, false);

						bPassed &= Check(std::abs(Character->GetActorLocation().Z - PrePushLoc.Z) < 1e-3f &&
							CutComp->GetPhotoCutHistoryCount() == 0,
							"Rewinding post-push placement must restore exact pre-push player location and world cut state");
					}
				}
			}

			OwnedMeshes.Reset();
			World->DestroyWorld();
		}
		PhysicsSystem.Shutdown();
	}

	// Slice 8: FStagedPlacementColliders reusable preview body pose updates (UpdatePlacement safety workflow)
	{
		FPhysicsSystem PhysicsSystem;
		bPassed &= Check(PhysicsSystem.Init(), "FPhysicsSystem::Init must succeed for Slice 8 preview collider tests");
		UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PreviewSafetyColliderWorld"), &PhysicsSystem);
		bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
			"Headless UWorld::CreateWorld must initialize physics scene for Slice 8");
		if (World && World->GetPhysicsScene())
		{
			World->SetPreviewPhysicsEnabled(true);
			FPhysScene& PhysScene = *World->GetPhysicsScene();
			TArray<TUniquePtr<UStaticMesh>> OwnedMeshes;
			bPassed &= Check(SpawnBoxActor(*World, FVector(0.0f, 0.0f, -25.0f), FVector(500.0f, 500.0f, 25.0f), OwnedMeshes) != nullptr &&
				SpawnBoxActor(*World, FVector(0.0f, 0.0f, 240.0f), FVector(500.0f, 500.0f, 25.0f), OwnedMeshes) != nullptr &&
				SpawnBoxActor(*World, FVector(55.0f, 0.0f, 100.0f), FVector(10.0f, 200.0f, 120.0f), OwnedMeshes) != nullptr &&
				SpawnBoxActor(*World, FVector(-55.0f, 0.0f, 100.0f), FVector(10.0f, 200.0f, 120.0f), OwnedMeshes) != nullptr &&
				SpawnBoxActor(*World, FVector(0.0f, 55.0f, 100.0f), FVector(200.0f, 10.0f, 120.0f), OwnedMeshes) != nullptr &&
				SpawnBoxActor(*World, FVector(0.0f, -55.0f, 100.0f), FVector(200.0f, 10.0f, 120.0f), OwnedMeshes) != nullptr,
				"Slice 8 enclosed chamber must spawn");

			PhotoPlacementSafety::FStagedPlacementColliders PreviewColliders;
			const int32 BoxIdx = PreviewColliders.AddBoxCollider(
				PhysScene,
				FTransform(FQuat::Identity(), FVector(0.0f, 0.0f, 15.0f)),
				FVector(40.0f, 40.0f, 15.0f),
				FName("BlockAll"));
			bPassed &= Check(BoxIdx != INDEX_NONE && PreviewColliders.GetBoundScene() == &PhysScene,
				"FStagedPlacementColliders::AddBoxCollider must initialize detached kinematic body");

			TArray<const FBodyInstance*> Incoming;
			PreviewColliders.AppendBodyPtrs(Incoming);
			PhotoPlacementSafety::FPlayerCapsuleParams Capsule;
			Capsule.Center = FVector(0.0f, 0.0f, 100.8f);
			Capsule.Radius = 35.0f;
			Capsule.HalfHeight = 100.0f;

			const PhotoPlacementSafety::FPlacementEscapeResult BlockedRes =
				PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming);
			bPassed &= Check(BlockedRes.Status == PhotoPlacementSafety::EPlacementEscapeStatus::Blocked &&
				!BlockedRes.IsAllowed(),
				"Aiming preview collider overlapping player inside tight chamber must report Blocked");

			// Move the exact same cached body away (simulating aiming away on next frame)
			PreviewColliders.SetColliderTransform(
				BoxIdx, FTransform(FQuat::Identity(), FVector(300.0f, 0.0f, 15.0f)));
			const PhotoPlacementSafety::FPlacementEscapeResult ClearRes =
				PhotoPlacementSafety::ResolvePlayerPlacementEscape(*World, Capsule, Incoming);
			bPassed &= Check(ClearRes.Status == PhotoPlacementSafety::EPlacementEscapeStatus::Clear &&
				ClearRes.IsAllowed(),
				"Moving cached preview collider away via SetColliderTransform must restore Clear/Allowed");

			PreviewColliders.Reset();
			OwnedMeshes.Reset();
			World->DestroyWorld();
		}
		delete World;
		PhysicsSystem.Shutdown();
	}

	return bPassed ? 0 : 1;
}
