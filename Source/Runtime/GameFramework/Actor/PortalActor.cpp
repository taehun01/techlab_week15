#include "EnginePCH.h"
#include "GameFramework/Actor/PortalActor.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/PawnMovementComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Render/SceneRenderData.h"
#include "Render/SceneViewTargets.h"
#include "Serialization/StructuredArchive.h"

// 포탈 전면을 로컬 +X로 두고 창의 기존 위치에 외장 메시를 배치한다.
APortalActor::APortalActor()
{
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>("PortalRoot");
	SetRootComponent(Root);

	Frame = CreateDefaultSubobject<UStaticMeshComponent>("Frame");
	Frame->SetupAttachment(Root);
	Frame->SetRelativeRotation(FRotator(90.0f, 0.0f, 0.0f));
	Frame->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("PortalCabinet"));
	Frame->SetCollisionProfileName(FName("NoCollision"));
	Frame->bGenerateOverlapEvents = false;
}

// 액터가 제거되면 보조 뷰의 GPU 자원도 해제한다.
APortalActor::~APortalActor() = default;

// 기존 씬에 저장된 임시 토러스 메시를 포탈 외장으로 교체한다.
void APortalActor::Serialize(FStructuredArchive::FRecord Record)
{
	Super::Serialize(Record);
	if (!Record.GetUnderlyingArchive().IsLoading())
		return;

	UStaticMesh* SavedMesh = Frame->GetStaticMesh();
	if (SavedMesh && SavedMesh->GetPath() == "Torus")
		Frame->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("PortalCabinet"));
}

// 가까운 포탈을 찾아 플레이어의 카메라가 목적지 카메라의 위치와 회전을 갖도록 이동한다.
bool APortalActor::TryTeleportPlayer(APlayerController& Controller)
{
	UWorld* World = Controller.GetWorld();
	APawn* Pawn = Controller.GetPawn();
	USceneComponent* Root = Pawn ? Pawn->GetRootComponent() : nullptr;
	ULevel* Level = World ? World->GetPersistentLevel() : nullptr;
	if (!Level || !Root || !World->IsGameWorld() || !World->HasBegunPlay() || World->IsPaused() || Controller.IsMoveInputIgnored())
		return false;

	FMinimalViewInfo PlayerView;
	Pawn->CalcCamera(0.0f, PlayerView);
	constexpr float InteractionDistance = 220.0f;
	float ClosestDistanceSquared = InteractionDistance * InteractionDistance;
	const UCameraComponent* DestinationCamera = nullptr;
	for (AActor* Actor : Level->GetActors())
	{
		const APortalActor* Portal = Cast<APortalActor>(Actor);
		if (!Portal || World->IsPendingDestroy(Portal) || !Portal->Frame->IsRegistered() || !Portal->Frame->IsShown(true))
			continue;
		const float DistanceSquared = (Portal->Frame->GetWorldLocation() - PlayerView.Location).SizeSquared();
		if (DistanceSquared >= ClosestDistanceSquared)
			continue;
		const UCameraComponent* Camera = Portal->FindDestinationCamera();
		if (Camera && Camera->IsRegistered())
		{
			DestinationCamera = Camera;
			ClosestDistanceSquared = DistanceSquared;
		}
	}
	if (!DestinationCamera)
		return false;

	bool bUsesControlRotation = false;
	for (const UActorComponent* Component : Pawn->GetComponents())
	{
		if (const UCameraComponent* Camera = Cast<UCameraComponent>(Component))
		{
			bUsesControlRotation = Camera->bUsePawnControlRotation;
			break;
		}
	}

	const FRotator DestinationRotation = DestinationCamera->GetWorldRotation();
	const FMatrix CurrentRootRotation = Root->GetWorldRotation().Quaternion().ToFMatrix();
	const FMatrix UndoCurrentViewRotation = PlayerView.Rotation.Quaternion().ToFMatrix().GetTransposed();
	const FMatrix DestinationRootRotation = bUsesControlRotation
	    ? FRotator(0.0f, DestinationRotation.Yaw, 0.0f).Quaternion().ToFMatrix()
	    : CurrentRootRotation * UndoCurrentViewRotation * DestinationRotation.Quaternion().ToFMatrix();
	const FVector LocalCameraOffset = CurrentRootRotation.GetTransposed().TransformVector(PlayerView.Location - Root->GetWorldLocation());
	const FVector DestinationLocation = DestinationCamera->GetWorldLocation() - DestinationRootRotation.TransformVector(LocalCameraOffset);
	const FRotator RootRotation = MatrixToRotator(DestinationRootRotation);

	if (const UCapsuleComponent* Capsule = Cast<UCapsuleComponent>(Root))
	{
		const FCollisionShape Shape = FCollisionShape::MakeCapsule(Capsule->GetScaledCapsuleRadius(), Capsule->GetScaledCapsuleHalfHeight());
		TArray<FOverlapResult> Overlaps;
		if (World->OverlapMultiByChannel(Overlaps, DestinationLocation, RootRotation.Quaternion(), ECC_Pawn, Shape, FCollisionQueryParams(Pawn)))
			return false;
	}

	Controller.StopFollowingPath();
	Pawn->ConsumeMovementInputVector();
	if (UPawnMovementComponent* Movement = Pawn->GetMovementComponent())
		Movement->StopMovementImmediately();
	Root->SetWorldLocationAndRotation(DestinationLocation, RootRotation, false);
	Controller.ControlRotation = DestinationRotation;
	return true;
}

// 씬을 불러오거나 PIE로 복제한 뒤에도 현재 레벨에서 카메라를 찾는다.
const UCameraComponent* APortalActor::FindDestinationCamera() const
{
	if (DestinationCameraName.IsNone() || !GetLevel())
		return nullptr;

	for (AActor* Actor : GetLevel()->GetActors())
	{
		if (Actor && Actor->GetFName() == DestinationCameraName && !GetWorld()->IsPendingDestroy(Actor))
		{
			const ACameraActor* Camera = Cast<ACameraActor>(Actor);
			return Camera ? Camera->GetCameraComponent() : nullptr;
		}
	}
	return nullptr;
}
