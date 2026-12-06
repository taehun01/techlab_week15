#include "EnginePCH.h"
#include "GameFramework/Actor/PortalActor.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Collision/HitResult.h"
#include "Components/CapsuleComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Components/PawnMovementComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Particles/ParticleSystem.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Render/Material.h"
#include "Render/SceneRenderData.h"
#include "Render/SceneViewTargets.h"
#include "Render/Mesh.h"
#include "Render/GeometryGenerator.h"
#include "Serialization/StructuredArchive.h"

#include <algorithm>

namespace
{
	constexpr float ApproachDuration = 1.0f;
	constexpr float ExpansionDuration = 1.0f;
	constexpr float FramingDistance = 105.0f;
	constexpr float PortalInteractDistance = 260.0f;
	bool GArrivedByPortalActor = false;

	// 접근 경로는 스윕으로, 제자리의 도착 공간은 겹침 검사로 확인한다.
	bool IsPawnPathBlocked(const APawn& Pawn, const FVector& Start, const FTransform& Goal)
	{
		const auto* Capsule = Cast<UCapsuleComponent>(Pawn.GetRootComponent());
		if (!Capsule || !Capsule->IsQueryCollisionEnabled())
			return false;

		const float Radius = Capsule->GetScaledCapsuleRadius();
		const float Inset = std::min(0.05f, Radius * 0.1f);
		const FCollisionShape Shape = FCollisionShape::MakeCapsule(Radius - Inset, Capsule->GetScaledCapsuleHalfHeight() - Inset);
		const UWorld* World = Pawn.GetWorld();
		const FCollisionQueryParams Params(&Pawn);
		if ((Goal.Location - Start).SizeSquared() <= SMALL_NUMBER)
		{
			TArray<FOverlapResult> Overlaps;
			return World->OverlapMultiByChannel(Overlaps, Goal.Location, Goal.Rotation, ECC_Pawn, Shape, Params);
		}
		FHitResult Hit;
		return World->SweepSingleByChannel(Hit, Start, Goal.Location, Goal.Rotation, ECC_Pawn, Shape, Params);
	}

	// 전환 동안 남아 있는 이동 입력과 속도가 포즈를 바꾸지 않게 한다.
	void StopPawnMovement(APawn& Pawn)
	{
		Pawn.ConsumeMovementInputVector();
		if (UPawnMovementComponent* Movement = Pawn.GetMovementComponent())
			Movement->StopMovementImmediately();
	}
}

// 포탈 전면을 로컬 +X로 두고 창의 기존 위치에 외장 메시를 배치한다.
struct APortalActor::FPhotoCutState
{
	TUniquePtr<UStaticMesh> Mesh;
	UStaticMeshComponent* Component = nullptr;
	FBodyInstance Collision;
	bool bUsedDefaultCollision = false;
	bool bVisible = false;
	bool bWasCut = false;
};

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

	// 팀 공용 텔레포터 FBX 본체: 원형 스크린(K_Static, 중심 (-37, 0, 158.08), 반경 26.3)을 PortalRoot 원점에 정렬한다.
	TeleporterMesh = CreateDefaultSubobject<UStaticMeshComponent>("TeleporterMesh");
	TeleporterMesh->SetupAttachment(Root);
	TeleporterMesh->SetRelativeLocation(FVector(36.2f, 0.0f, -158.08f));
	TeleporterMesh->SetCollisionProfileName(FName("NoCollision"));
	TeleporterMesh->bGenerateOverlapEvents = false;

	DamagedParticles = CreateDefaultSubobject<UParticleSystemComponent>("PortalDamagedFX");
	DamagedParticles->SetupAttachment(Root);
	DamagedParticles->SetRelativeScale3D(FVector(2.2f, 2.2f, 2.2f));
	DamagedParticles->SetMobility(EComponentMobility::Movable);
	DamagedParticles->SetAutoActivate(false);
	DamagedParticles->SetVisibility(false);

	ActiveParticles = CreateDefaultSubobject<UParticleSystemComponent>("PortalActiveFX");
	ActiveParticles->SetupAttachment(Root);
	ActiveParticles->SetRelativeLocation(FVector(10.0f, 0.0f, 0.0f));
	ActiveParticles->SetMobility(EComponentMobility::Movable);
	ActiveParticles->SetAutoActivate(false);
	ActiveParticles->SetVisibility(false);

	ApplyFrameStyle();
}

// 액터가 제거되면 보조 뷰의 GPU 자원도 해제한다.
APortalActor::~APortalActor() = default;

void APortalActor::PostConstruct()
{
	Super::PostConstruct();
	ApplyFrameStyle();
}

void APortalActor::BeginPlay()
{
	Super::BeginPlay();
	ActivePowerSources.Reset();
	ApplyFrameStyle();
}

bool APortalActor::ConsumeArrivedByPortal()
{
	const bool bResult = GArrivedByPortalActor;
	GArrivedByPortalActor = false;
	return bResult;
}

bool APortalActor::IsPowered() const
{
	return !bRequiresPower || ActivePowerSources.Num() >= std::max(1, RequiredPowerSources);
}

void APortalActor::SetPowerSourceState(const FString& SourceName, bool bPowered)
{
	const int32 Index = ActivePowerSources.Find(SourceName);
	if (bPowered && Index == INDEX_NONE)
		ActivePowerSources.Add(SourceName);
	else if (!bPowered && Index != INDEX_NONE)
		ActivePowerSources.RemoveAt(Index);
	UpdateActiveParticles();
}

const UStaticMeshComponent* APortalActor::GetVisualFrame() const
{
	if (bUseTeleporterMesh && TeleporterMesh && TeleporterMesh->GetStaticMesh())
		return TeleporterMesh;
	return Frame;
}

bool APortalActor::IsVisualShown(bool bGameView) const
{
	const UStaticMeshComponent* Visual = GetVisualFrame();
	return Visual && Visual->IsRegistered() && Visual->IsShown(bGameView);
}

// 원형 창의 로컬 좌표를 월드 좌표로 변환하는 행렬을 반환한다.
FMatrix APortalActor::GetWindowWorldMatrix() const
{
	return Frame->GetWorldMatrix();
}

float APortalActor::GetWindowRadius() const
{
	if (bUseTeleporterMesh && TeleporterMesh && TeleporterMesh->GetStaticMesh())
		return 26.35f;
	return FGeometryGenerator::PortalOpeningRadius + 0.55f;
}

// 포탈의 흑백 설정이나 프레임 전체의 머티리얼 스타일을 창에 반영한다.
bool APortalActor::UsesGrayscaleWindow(const UStaticMeshComponent& VisualFrame) const
{
	if (bGrayscaleFrame)
		return true;

	const int32 NumMaterials = VisualFrame.GetNumMaterials();
	for (int32 Slot = 0; Slot < NumMaterials; ++Slot)
	{
		const UMaterial* Material = VisualFrame.GetMaterial(Slot);
		if (!Material || Material->RenderStyle != EMaterialRenderStyle::Grayscale)
			return false;
	}
	return NumMaterials > 0;
}

void APortalActor::ApplyFrameStyle()
{
	UStaticMesh* FbxMesh = bUseTeleporterMesh
		? UAssetManager::GetAssetByPath<UStaticMesh>("Models/Teleporter/Teleporter_Static.fbx.bin")
		: nullptr;
	const bool bShowFbx = FbxMesh != nullptr;
	if (TeleporterMesh)
	{
		if (TeleporterMesh->GetStaticMesh() != FbxMesh)
			TeleporterMesh->SetStaticMesh(FbxMesh);
		TeleporterMesh->SetVisibility(bShowFbx);
	}
	if (Frame)
		Frame->SetVisibility(!bShowFbx);

	if (bGrayscaleFrame)
	{
		auto ApplyGray = [](UStaticMeshComponent* Comp)
		{
			if (!Comp)
				return;
			const int32 NumMats = Comp->GetNumMaterials();
			for (int32 Slot = 0; Slot < NumMats; ++Slot)
			{
				if (UMaterial* Src = Comp->GetMaterial(Slot))
				{
					if (Src->RenderStyle != EMaterialRenderStyle::Grayscale)
					{
						UMaterial* Gray = UMaterial::CreateInstance(Src);
						Gray->RenderStyle = EMaterialRenderStyle::Grayscale;
						Gray->SyncLegacyStates();
						Comp->SetMaterial(Slot, Gray);
					}
				}
			}
		};
		ApplyGray(Frame);
		ApplyGray(TeleporterMesh);
	}

	SyncParticleRenderStyle();
	UpdateActiveParticles();
}

void APortalActor::EndPlay()
{
	if (ActiveParticles)
	{
		ActiveParticles->Deactivate();
		ActiveParticles->ResetParticles();
		ActiveParticles->SetVisibility(false);
	}
	if (CutFrame)
		DestroyComponent(CutFrame);
	CutFrame = nullptr;
	CutFrameMesh.reset();
	while (!PhotoCutHistory.IsEmpty())
		DiscardOldestPhotoCut();
	Super::EndPlay();
}

const UStaticMeshComponent* APortalActor::GetPhotoCutSource() const
{
	return bPhotoCut ? CutFrame : GetVisualFrame();
}

UStaticMeshComponent* APortalActor::StagePhotoCut(UStaticMesh& Mesh)
{
	const UStaticMeshComponent* Source = GetPhotoCutSource();
	if (!Source)
		return nullptr;

	auto* Replacement = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
	if (!Replacement)
		return nullptr;

	Replacement->SetVisibility(false);
	Replacement->SetMobility(EComponentMobility::Static);
	Replacement->SetupAttachment(Source->GetAttachParent(), EAttachmentRule::KeepRelative);
	Replacement->SetTransform(Source->GetTransform());
	Mesh.UseRuntimeTriangleMeshCollision();

	FBodyInstance Settings;
	Settings.CopyBodyInstancePropertiesFrom(Source->GetBodyInstance());
	Settings.bSimulatePhysics = false;
	// The intact portal may allow passage without collision. A disabled remnant is solid.
	if (Settings.CollisionEnabled == ECollisionEnabled::NoCollision)
		Settings.SetCollisionProfileName(FName("BlockAll"));
	if (!Replacement->PrepareStaticMeshCollision(Mesh, Settings))
	{
		DestroyComponent(Replacement);
		return nullptr;
	}
	return Replacement;
}

void APortalActor::CommitPhotoCut(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Mesh, const FFrustumPlanes& WindowCut)
{
	UStaticMeshComponent* Source = bPhotoCut ? CutFrame : (bUseTeleporterMesh && TeleporterMesh && TeleporterMesh->GetStaticMesh() ? TeleporterMesh : Frame);
	auto Previous = MakeUnique<FPhotoCutState>();
	Previous->Component = Source;
	Previous->Mesh = std::move(CutFrameMesh);
	Previous->Collision.CopyBodyInstancePropertiesFrom(Source->GetBodyInstance());
	Previous->bUsedDefaultCollision = Source->UsesDefaultCollision();
	Previous->bVisible = Source->IsVisible();
	Previous->bWasCut = bPhotoCut;
	PhotoCutHistory.Add(std::move(Previous));
	PhotoWindowCuts.Add(WindowCut);

	bPhotoCut = true;
	CutFrame = Replacement;
	CutFrameMesh = std::move(Mesh);
	Source->SetVisibility(false);
	Source->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	if (CutFrame)
	{
		CutFrame->SetVisibility(true);
		CutFrame->RegisterComponent();
	}
	UpdateDamagedParticles();
	UpdateActiveParticles();
}

void APortalActor::UndoPhotoCut()
{
	if (PhotoCutHistory.IsEmpty())
		return;

	auto Previous = std::move(PhotoCutHistory.Last());
	PhotoCutHistory.Pop();
	PhotoWindowCuts.Pop();
	if (CutFrame)
		DestroyComponent(CutFrame);
	CutFrameMesh = std::move(Previous->Mesh);
	CutFrame = Previous->bWasCut ? Previous->Component : nullptr;
	bPhotoCut = Previous->bWasCut;
	Previous->Component->SetVisibility(Previous->bVisible);
	Previous->Component->GetBodyInstance().CopyBodyInstancePropertiesFrom(Previous->Collision);
	Previous->Component->SetUseDefaultCollision(Previous->bUsedDefaultCollision);
	Previous->Component->RecreatePhysicsState();
	UpdateDamagedParticles();
	UpdateActiveParticles();
}

EMaterialRenderStyle APortalActor::ResolveParticleRenderStyle() const
{
	const UStaticMeshComponent* Visual = GetVisualFrame();
	if (Visual && Visual->PhotoRenderStyle != EMaterialRenderStyle::Default)
		return Visual->PhotoRenderStyle;
	if (CutFrame && CutFrame->PhotoRenderStyle != EMaterialRenderStyle::Default)
		return CutFrame->PhotoRenderStyle;
	if (bGrayscaleFrame)
		return EMaterialRenderStyle::Grayscale;
	if (Visual)
	{
		for (int32 Slot = 0; Slot < Visual->GetNumMaterials(); ++Slot)
		{
			if (const UMaterial* Mat = Visual->GetMaterial(Slot))
			{
				if (Mat->RenderStyle != EMaterialRenderStyle::Default)
					return Mat->RenderStyle;
			}
		}
	}
	return EMaterialRenderStyle::Default;
}

void APortalActor::SyncParticleRenderStyle()
{
	const EMaterialRenderStyle Style = ResolveParticleRenderStyle();
	if (ActiveParticles)
		ActiveParticles->PhotoRenderStyle = Style;
	if (DamagedParticles)
		DamagedParticles->PhotoRenderStyle = Style;
}

void APortalActor::UpdateDamagedParticles()
{
	if (!DamagedParticles)
		return;

	SyncParticleRenderStyle();

	if (bPhotoCut && CutFrame != nullptr)
	{
		if (!DamagedParticles->GetTemplate())
		{
			if (UParticleSystem* FX = UAssetManager::LoadParticleSystem("Engine/Particles/BatteryDamaged.particle"))
				DamagedParticles->SetTemplate(FX);
		}
		if (!DamagedParticles->IsRegistered())
			DamagedParticles->RegisterComponent();
		DamagedParticles->SetVisibility(true);
		DamagedParticles->Activate(true);
	}
	else
	{
		DamagedParticles->Deactivate();
		DamagedParticles->ResetParticles();
		DamagedParticles->SetVisibility(false);
	}
}

void APortalActor::UpdateActiveParticles()
{
	if (!ActiveParticles || !GetWorld())
		return;

	SyncParticleRenderStyle();

	if (IsOperational())
	{
		if (!ActiveParticles->GetTemplate())
		{
			if (UParticleSystem* FX = UAssetManager::LoadParticleSystem("Engine/Particles/TeleporterActive.particle"))
				ActiveParticles->SetTemplate(FX);
		}
		if (!ActiveParticles->IsRegistered())
			ActiveParticles->RegisterComponent();
		ActiveParticles->SetVisibility(true);
		if (!ActiveParticles->IsActive() || ActiveParticles->GetEmitterInstances().IsEmpty())
			ActiveParticles->Activate(true);
		else
			ActiveParticles->SetComponentTickEnabled(true);
	}
	else
	{
		ActiveParticles->Deactivate();
		ActiveParticles->ResetParticles();
		ActiveParticles->SetVisibility(false);
	}
}

void APortalActor::DiscardOldestPhotoCut()
{
	if (PhotoCutHistory.IsEmpty())
		return;

	if (PhotoCutHistory[0]->bWasCut && PhotoCutHistory[0]->Component)
		DestroyComponent(PhotoCutHistory[0]->Component);
	// 되감기 기록이 만료되어도 창에는 이미 확정된 절삭 영역을 유지한다.
	PhotoCutHistory.RemoveAt(0);
}

// 기존 씬에 저장된 임시 토러스 메시를 포탈 외장으로 교체한다.
void APortalActor::Serialize(FStructuredArchive::FRecord Record)
{
	Super::Serialize(Record);
	if (!Record.GetUnderlyingArchive().IsLoading())
		return;

	UStaticMesh* SavedMesh = Frame->GetStaticMesh();
	if (SavedMesh && SavedMesh->GetPath() == "Torus")
		Frame->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("PortalCabinet"));
	ApplyFrameStyle();
}

// 에디터에서 포탈 외형과 흑백 프레임 속성 변경을 즉시 반영한다.
void APortalActor::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);
	if (Property.Name == "bGrayscaleFrame" && !bGrayscaleFrame)
	{
		if (Frame)
			Frame->ClearOverrideMaterials();
		if (TeleporterMesh)
			TeleporterMesh->ClearOverrideMaterials();
	}
	ApplyFrameStyle();
}

APortalActor* APortalActor::FindNearbyPortal(APlayerController& Controller)
{
	UWorld* World = Controller.GetWorld();
	APawn* Pawn = Controller.GetPawn();
	USceneComponent* Root = Pawn ? Pawn->GetRootComponent() : nullptr;
	ULevel* Level = World ? World->GetPersistentLevel() : nullptr;
	if (!Level || !Root || !World->IsGameWorld() || !World->HasBegunPlay() || World->IsPaused() ||
	    Controller.IsMoveInputIgnored() || Controller.IsPortalTransitionActive())
		return nullptr;

	FMinimalViewInfo PlayerView;
	Pawn->CalcCamera(0.0f, PlayerView);
	if (PlayerView.bIsOrthogonal)
		return nullptr;

	float ClosestDistanceSquared = PortalInteractDistance * PortalInteractDistance;
	APortalActor* ClosestPortal = nullptr;
	for (AActor* Actor : Level->GetActors())
	{
		APortalActor* Portal = Cast<APortalActor>(Actor);
		if (!Portal || Portal->bPhotoCut || World->IsPendingDestroy(Portal) || !Portal->IsVisualShown(true))
			continue;
		const FVector ToPortal = Portal->Frame->GetWorldLocation() - PlayerView.Location;
		const float DistanceSquared = ToPortal.SizeSquared();
		if (DistanceSquared >= ClosestDistanceSquared)
			continue;
		const UCameraComponent* Camera = Portal->FindDestinationCamera();
		if (Camera && Camera->IsRegistered())
		{
			ClosestPortal = Portal;
			ClosestDistanceSquared = DistanceSquared;
		}
	}
	return ClosestPortal;
}

// 플레이어 가까이에서 쓸 수 있는 포탈의 전환을 시작한다.
bool APortalActor::TryTeleportPlayer(APlayerController& Controller)
{
	UWorld* World = Controller.GetWorld();
	APawn* Pawn = Controller.GetPawn();
	USceneComponent* Root = Pawn ? Pawn->GetRootComponent() : nullptr;
	ULevel* Level = World ? World->GetPersistentLevel() : nullptr;
	if (!Level || !Root || !World->IsGameWorld() || !World->HasBegunPlay() || World->IsPaused() ||
	    Controller.IsMoveInputIgnored() || Controller.IsPortalTransitionActive())
		return false;
	const APlayerCameraManager* CameraManager = Controller.GetCameraManager();
	if (!CameraManager || CameraManager->IsBlending() || CameraManager->GetViewTarget().Target.Get() != Pawn)
		return false;

	FMinimalViewInfo PlayerView;
	Pawn->CalcCamera(0.0f, PlayerView);
	if (PlayerView.bIsOrthogonal)
		return false;
	float ClosestDistanceSquared = PortalInteractDistance * PortalInteractDistance;
	APortalActor* ClosestPortal = nullptr;
	const UCameraComponent* DestinationCamera = nullptr;
	for (AActor* Actor : Level->GetActors())
	{
		APortalActor* Portal = Cast<APortalActor>(Actor);
		if (!Portal || !Portal->IsOperational() || World->IsPendingDestroy(Portal) || !Portal->IsVisualShown(true))
			continue;
		const FVector ToPortal = Portal->Frame->GetWorldLocation() - PlayerView.Location;
		const float DistanceSquared = ToPortal.SizeSquared();
		if (DistanceSquared >= ClosestDistanceSquared)
			continue;
		const UCameraComponent* Camera = Portal->FindDestinationCamera();
		if (Camera && Camera->IsRegistered())
		{
			ClosestPortal = Portal;
			DestinationCamera = Camera;
			ClosestDistanceSquared = DistanceSquared;
		}
	}
	return ClosestPortal && ClosestPortal->BeginTeleport(Controller, PlayerView, *DestinationCamera);
}

// 창에 접근할 마지막 시점과 그 시점에 대응하는 출구 위치를 준비한다.
bool APortalActor::BeginTeleport(APlayerController& Controller, const FMinimalViewInfo& PlayerView, const UCameraComponent& Exit)
{
	APawn& Pawn = *Controller.GetPawn();
	const USceneComponent& Root = *Pawn.GetRootComponent();
	StartView = FTransform(PlayerView.Rotation, PlayerView.Location);
	const FMatrix RootRotation = Root.GetWorldRotation().Quaternion().ToFMatrix();
	ViewToPawnRotation = RootRotation * StartView.Rotation.ToFMatrix().GetTransposed();
	LocalCameraOffset = RootRotation.GetTransposed().TransformVector(PlayerView.Location - Root.GetWorldLocation());

	bUsesControlRotation = false;
	for (const UActorComponent* Component : Pawn.GetComponents())
	{
		if (const UCameraComponent* Camera = Cast<UCameraComponent>(Component))
		{
			bUsesControlRotation = Camera->bUsePawnControlRotation;
			break;
		}
	}

	const FVector EntryCenter = Frame->GetWorldLocation();
	const FVector EntryNormal = Frame->GetWorldRotation().Quaternion().GetUpVector();
	const float EntrySide = FVector::Dot(PlayerView.Location - EntryCenter, EntryNormal) >= 0.0f ? 1.0f : -1.0f;
	constexpr float ClosestApproach = 2.0f;
	const float ApproachDistance = FMath::Clamp(PlayerView.NearClip - 0.05f, ClosestApproach, 10.0f);
	const FVector CrossingLocation = EntryCenter + EntryNormal * (EntrySide * ApproachDistance);
	const FMatrix EntryToExit = GetEntryToExitTransform(CrossingLocation, Exit);
	const FMatrix ApproachRotation = Exit.GetWorldRotation().Quaternion().ToFMatrix() * EntryToExit.Inverse();
	const FRotator FacingRotation = MatrixToRotator(ApproachRotation);
	ApproachView = FTransform(FacingRotation, EntryCenter + EntryNormal * (EntrySide * FramingDistance));
	CrossingView = FTransform(FacingRotation, CrossingLocation);

	const bool bCrossMap = !NextMapPath.empty();
	FTransform ExitPawnPose = GetPawnPose(GetExitView(Exit));
	if (!bCrossMap && ApproachDistance > ClosestApproach && IsPawnPathBlocked(Pawn, ExitPawnPose.Location, ExitPawnPose))
	{
		// 기울어진 출구 뒤에서 캡슐이 바닥에 닿으면 창 면에 더 가까운 시점을 쓴다.
		CrossingView.Location = EntryCenter + EntryNormal * (EntrySide * ClosestApproach);
		ExitPawnPose = GetPawnPose(GetExitView(Exit));
	}
	const FVector PawnStart = Root.GetWorldLocation();
	if (IsPawnPathBlocked(Pawn, PawnStart, GetPawnPose(ApproachView)))
	{
		if (!bCrossMap || ApproachView.Location.Z >= StartView.Location.Z)
			return false;

		// 다른 맵으로 이동할 때 낮은 창에 맞춰 캡슐이 바닥으로 내려가면 현재 눈높이로 접근한다.
		ApproachView.Location.Z = StartView.Location.Z;
		if (IsPawnPathBlocked(Pawn, PawnStart, GetPawnPose(ApproachView)))
			return false;
	}
	if (!bCrossMap && IsPawnPathBlocked(Pawn, ExitPawnPose.Location, ExitPawnPose))
		return false;

	TransitionElapsed = 0.0f;
	if (bShowLockScreen && !CaptureTargets)
		bArrivalPreviewAttempted = false;
	Controller.StopFollowingPath();
	StopPawnMovement(Pawn);
	Controller.ActivePortal = this;
	Controller.OnPortalEntered();
	return true;
}

// 창 앞까지 접근하고 원형 화면이 뷰포트를 덮은 다음 가상 카메라의 시점으로 건너간다.
bool APortalActor::UpdateTeleport(APlayerController& Controller, float DeltaTime)
{
	constexpr float TotalDuration = ApproachDuration + ExpansionDuration;
	const bool bCrossing = TransitionElapsed >= TotalDuration;
	const bool bCrossMap = !NextMapPath.empty();
	if (bCrossing && bCrossMap)
	{
		// 다음 틱에도 출발 씬이 남아 있으면 전환을 종료하고 조작을 돌려준다.
		GArrivedByPortalActor = false;
		return false;
	}

	APawn* Pawn = Controller.GetPawn();
	USceneComponent* Root = Pawn ? Pawn->GetRootComponent() : nullptr;
	const UCameraComponent* Exit = FindDestinationCamera();
	if (!IsOperational() || !Root || !Exit || !Exit->IsRegistered() || !IsVisualShown(true) || GetWorld()->IsPendingDestroy(this))
		return false;

	// 프레임 간격이 길어도 창 크기의 시작 프레임과 화면을 덮은 마지막 프레임을 그린다.
	const float PhaseEnd = TransitionElapsed < ApproachDuration ? ApproachDuration : TotalDuration;
	const float PreviousElapsed = TransitionElapsed;
	TransitionElapsed = FMath::Clamp(TransitionElapsed + DeltaTime, 0.0f, PhaseEnd);
	const float Alpha = GetApproachAlpha();
	const FTransform ViewPose = bCrossing ? GetExitView(*Exit) : FTransform(
	    FMath::LerpRotator(StartView.Rotation.ToFRotator(), ApproachView.Rotation.ToFRotator(), Alpha),
	    FMath::Lerp(StartView.Location, ApproachView.Location, Alpha));
	const FTransform PawnPose = GetPawnPose(ViewPose);
	const FVector SweepStart = bCrossing ? PawnPose.Location : Root->GetWorldLocation();
	if (IsPawnPathBlocked(*Pawn, SweepStart, PawnPose))
		return false;

	StopPawnMovement(*Pawn);
	Root->SetWorldLocationAndRotation(PawnPose.Location, PawnPose.Rotation.ToFRotator(), false);
	Controller.ControlRotation = ViewPose.Rotation.ToFRotator();
	if (PreviousElapsed <= ApproachDuration && TransitionElapsed > ApproachDuration)
		Controller.OnPortalExpansionStarted();

	// 화면을 덮는 프레임에 씬 교체를 예약하고 렌더링까지 포탈을 활성 상태로 유지한다.
	if (bCrossMap && TransitionElapsed >= TotalDuration && GEngine)
	{
		GArrivedByPortalActor = true;
		KRS_LOG(Info, "[Portal] Expanding window complete -> traveling to {}", NextMapPath);
		GEngine->SetClientTravel(GetWorld(), FURL(NextMapPath));
	}
	return !bCrossing;
}

// 위치 보정 진행률을 계산하고 창이 확장되는 동안에는 1로 유지한다.
float APortalActor::GetApproachAlpha() const
{
	const float T = FMath::Clamp(TransitionElapsed / ApproachDuration, 0.0f, 1.0f);
	return T * T * (3.0f - 2.0f * T);
}

// 창 크기에서 화면 전체까지 펼쳐지는 진행률을 보간한다.
float APortalActor::GetWindowExpansion() const
{
	const float T = FMath::Clamp((TransitionElapsed - ApproachDuration) / ExpansionDuration, 0.0f, 1.0f);
	return T * T * (3.0f - 2.0f * T);
}

// 눈의 위치와 회전을 유지하도록 카메라 오프셋을 폰의 루트 자세에서 보정한다.
FTransform APortalActor::GetPawnPose(const FTransform& ViewPose) const
{
	const FMatrix PawnRotation = bUsesControlRotation
	    ? FRotator(0.0f, ViewPose.Rotation.ToFRotator().Yaw, 0.0f).Quaternion().ToFMatrix()
	    : ViewToPawnRotation * ViewPose.Rotation.ToFMatrix();
	return FTransform(MatrixToRotator(PawnRotation), ViewPose.Location - PawnRotation.TransformVector(LocalCameraOffset));
}

// 확장이 끝난 가상 카메라에 창 렌더링과 같은 좌표 변환을 적용한다.
FTransform APortalActor::GetExitView(const UCameraComponent& Exit) const
{
	const FMatrix CameraToWorld = CrossingView.GetLocalMatrix() * GetEntryToExitTransform(CrossingView.Location, Exit);
	return FTransform(MatrixToRotator(CameraToWorld), CameraToWorld.TransformPosition(FVector::ZeroVector));
}

// 입구 쪽 카메라의 위치와 방향을 출구 카메라 기준 좌표로 옮긴다.
FMatrix APortalActor::GetEntryToExitTransform(const FVector& ViewLocation, const UCameraComponent& Exit) const
{
	FMatrix EntryToWorld = Frame->GetWorldRotation().Quaternion().ToFMatrix();
	const FVector EntryCenter = Frame->GetWorldLocation();
	EntryToWorld.SetOrigin(EntryCenter);
	const FVector EntryNormal = EntryToWorld.TransformVector(FVector(0.0f, 0.0f, 1.0f));
	const float EntrySide = FVector::Dot(ViewLocation - EntryCenter, EntryNormal) >= 0.0f ? 1.0f : -1.0f;

	FMatrix ExitToWorld = Exit.GetWorldRotation().Quaternion().ToFMatrix();
	ExitToWorld.SetOrigin(Exit.GetWorldLocation());
	const FMatrix AcrossPortal(
	    0.0f, 0.0f, -1.0f, 0.0f,
	    0.0f, -EntrySide, 0.0f, 0.0f,
	    -EntrySide, 0.0f, 0.0f, 0.0f,
	    0.0f, 0.0f, 0.0f, 1.0f);
	return EntryToWorld.Inverse() * AcrossPortal * ExitToWorld;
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
