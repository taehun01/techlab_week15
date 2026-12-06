#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoAudio.h"
#include "Gameplay/PhotoPuzzle/PhotoGimmicks.h"
#include "Gameplay/PhotoPuzzle/PhotoInteraction.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "GameFramework/Actor/PortalActor.h"

#include "Asset/AssetManager.h"
#include "Components/BoxComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"

#include <algorithm>
#include <cmath>

namespace
{
// 되감기 중 복원되는 전원 변화는 조용히 처리한다.
void PlayPowerSound(const AActor& Actor, PhotoAudio::EEvent Event)
{
	const UWorld* World = Actor.GetWorld();
	if (!World)
		return;
	const auto* PC = Cast<APhotoPuzzlePlayerController>(World->GetPlayerController());
	if (!PC || !PC->IsRewinding())
		PhotoAudio::PlayOneShotAtLocation(World, Actor.GetActorLocation(), Event);
}

UMaterial* MakeGimmickMat(const FVector4& Color, EMaterialShadingModel Shading = EMaterialShadingModel::DefaultLit)
{
	const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	if (!Base)
		return nullptr;
	UMaterial* Mat = UMaterial::CreateInstance(Base);
	Mat->BaseColor = Color;
	Mat->BlendMode = EMaterialBlendMode::Opaque;
	Mat->ShadingModel = Shading;
	Mat->SyncLegacyStates();
	return Mat;
}

}

// 뷰파인더와 필터 장치에서 같은 한글 필터 이름을 사용한다.
const char* GetPhotoFilterLabel(EMaterialRenderStyle Style)
{
	switch (Style)
	{
	case EMaterialRenderStyle::Grayscale: return "흑백";
	case EMaterialRenderStyle::Painterly: return "수채화";
	case EMaterialRenderStyle::Sketch: return "스케치";
	case EMaterialRenderStyle::PixelArt: return "픽셀아트";
	default: return "기본";
	}
}

// ============================================================================
// APhotoStageSettingsActor
// ============================================================================
APhotoStageSettingsActor::APhotoStageSettingsActor()
{
	auto* Root = CreateDefaultSubobject<USceneComponent>("SettingsRoot");
	SetRootComponent(Root);
}

// ============================================================================
// APhotoCopierActor (03570.jpg)
// ============================================================================
APhotoCopierActor::APhotoCopierActor()
{
	RootBox = CreateDefaultSubobject<UBoxComponent>("CopierBox");
	SetRootComponent(RootBox);
	RootBox->BoxExtent = FVector(52.0f, 52.0f, 58.0f);
	RootBox->SetMobility(EComponentMobility::Static);
	RootBox->SetCollisionProfileName(FName("BlockAll"));

	BodyMesh = CreateDefaultSubobject<UStaticMeshComponent>("CopierMesh");
	BodyMesh->SetupAttachment(RootBox);
	BodyMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -58.0f));
	BodyMesh->SetCollisionProfileName(FName("NoCollision"));
	if (UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>("Models/Copier/Copier_Static.fbx.bin"))
		BodyMesh->SetStaticMesh(Mesh);
	else
	{
		BodyMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
		BodyMesh->SetRelativeLocation(FVector(0.0f, 0.0f, 0.0f));
		BodyMesh->SetRelativeScale3D(FVector(1.0f, 1.0f, 1.15f));
	}

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = "";
	Interactable->ActionLabel = "사진 복사 (3장 남음)";
	Interactable->MaxInteractDistance = 300.0f;

	CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
}

void APhotoCopierActor::BeginPlay()
{
	Super::BeginPlay();
	RemainingCopies = std::max(0, MaxCopies);
	RefreshPrompt();
}

void APhotoCopierActor::ConsumeCopy()
{
	if (RemainingCopies > 0)
		--RemainingCopies;
	RefreshPrompt();
}

void APhotoCopierActor::SetRemainingCopies(int32 NewCount)
{
	RemainingCopies = std::max(0, NewCount);
	RefreshPrompt();
}

void APhotoCopierActor::RefreshPrompt()
{
	if (!Interactable)
		return;
	if (RemainingCopies > 0)
	{
		Interactable->ActionLabel = "사진 복사 (" + std::to_string(RemainingCopies) + "장 남음)";
		Interactable->bInteractable = true;
	}
	else
	{
		Interactable->ActionLabel = "복사 가능 횟수를 모두 사용했습니다.";
		Interactable->bInteractable = false;
	}
}

// ============================================================================
// APhotoPowerPad (s01710.jpg, 06210.jpg, 10290.jpg)
// ============================================================================
APhotoPowerPad::APhotoPowerPad()
{
	PrimaryActorTick.bCanEverTick = true;

	PadBox = CreateDefaultSubobject<UBoxComponent>("PowerPadBox");
	SetRootComponent(PadBox);
	PadBox->BoxExtent = GetCollisionHalfExtent();
	PadBox->SetMobility(EComponentMobility::Static);
	PadBox->SetCollisionProfileName(FName("BlockAll"));

	UStaticMesh* CustomMesh = UAssetManager::GetAssetByPath<UStaticMesh>("Models/PowerPad/PowerPad_Static.fbx.bin");
	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");

	BaseMesh = CreateDefaultSubobject<UStaticMeshComponent>("PadBaseMesh");
	BaseMesh->SetupAttachment(PadBox);
	BaseMesh->SetCollisionProfileName(FName("NoCollision"));
	if (CustomMesh)
	{
		BaseMesh->SetStaticMesh(CustomMesh);
		BaseMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -4.0f));
	}
	else
	{
		BaseMesh->SetStaticMesh(Cube);
		BaseMesh->SetRelativeScale3D(FVector(1.12f, 1.12f, 0.06f));
		if (UMaterial* DarkMat = MakeGimmickMat(FVector4(0.05f, 0.06f, 0.07f, 1.0f)))
			BaseMesh->SetMaterial(0, DarkMat);
	}

	RimMesh = CreateDefaultSubobject<UStaticMeshComponent>("PadRimMesh");
	RimMesh->SetupAttachment(PadBox);
	RimMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -0.5f));
	RimMesh->SetRelativeScale3D(FVector(1.26f, 1.26f, 0.04f));
	RimMesh->SetStaticMesh(Cube);
	RimMesh->SetCollisionProfileName(FName("NoCollision"));
	RimMaterial = MakeGimmickMat(FVector4(0.86f, 0.16f, 0.20f, 1.0f), EMaterialShadingModel::Unlit);
	if (RimMaterial)
		RimMesh->SetMaterial(0, RimMaterial);
}

void APhotoPowerPad::BeginPlay()
{
	Super::BeginPlay();
	if (const UMaterial* Material = RimMesh->GetMaterial(0))
	{
		RimMaterial = UMaterial::CreateInstance(Material);
		RimMesh->SetMaterial(0, RimMaterial);
	}
	DetectedBatteryCount = 0;
	if (RequiredBatteryCount > 1)
	{
		InactiveIndicatorMaterial = MakeGimmickMat(FVector4(0.22f, 0.14f, 0.12f, 1.0f), EMaterialShadingModel::Unlit);
		ActiveIndicatorMaterial = MakeGimmickMat(FVector4(0.32f, 1.0f, 0.60f, 1.0f), EMaterialShadingModel::Unlit);
		UStaticMesh* Cylinder = UAssetManager::GetAssetByPath<UStaticMesh>("Cylinder");
		const float DiscScale = std::min(0.105f, 0.39f / RequiredBatteryCount);
		for (int32 Index = 0; Index < RequiredBatteryCount; ++Index)
		{
			auto* Indicator = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
			const float Y = 100.0f * ((Index + 0.5f) / RequiredBatteryCount - 0.5f);
			Indicator->SetRelativeLocation(FVector(73.0f, Y, -1.0f));
			Indicator->SetRelativeScale3D(FVector(DiscScale, DiscScale, 0.06f));
			Indicator->SetStaticMesh(Cylinder);
			Indicator->SetCollisionProfileName(FName("NoCollision"));
			Indicator->PhotoRenderStyle = RimMesh->PhotoRenderStyle;
			Indicator->SetMaterial(0, InactiveIndicatorMaterial);
			Indicator->RegisterComponent();
			ChargeIndicators.Add(Indicator);
		}
	}
	ApplyPowerState(false);
}

void APhotoPowerPad::EndPlay()
{
	if (bIsPowered)
		NotifyTargets(false);
	Super::EndPlay();
}

void APhotoPowerPad::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	UWorld* World = GetWorld();
	if (!World || !PadBox)
		return;

	const FVector PadPos = PadBox->GetWorldLocation();
	const int32 Required = std::max(1, RequiredBatteryCount);
	int32 BatteryCount = 0;
	for (ULevel* Level : World->GetLevels())
	{
		for (AActor* Actor : Level->GetActors())
		{
			auto* Battery = Cast<APhotoPuzzleBattery>(Actor);
			if (!Battery || World->IsPendingDestroy(Battery) || !Battery->CanProvidePower())
				continue;
			if (const UInteractableComponent* Inter = Battery->GetInteractable(); Inter && Inter->IsHeld())
				continue;
			const FVector BatPos = Battery->GetActorLocation();
			const float DistXY = std::hypot(BatPos.X - PadPos.X, BatPos.Y - PadPos.Y);
			const float Dz = BatPos.Z - PadPos.Z;
			if (DistXY <= DetectionRadius && Dz >= -12.0f && Dz <= DetectionHeight)
			{
				++BatteryCount;
				if (BatteryCount == Required)
					break;
			}
		}
		if (BatteryCount == Required)
			break;
	}

	if (BatteryCount != DetectedBatteryCount)
	{
		DetectedBatteryCount = BatteryCount;
		for (int32 Index = 0; Index < ChargeIndicators.Num(); ++Index)
			ChargeIndicators[Index]->SetMaterial(0, Index < BatteryCount ? ActiveIndicatorMaterial : InactiveIndicatorMaterial);
	}
	const bool bPowered = BatteryCount == Required;
	if (bPowered != bIsPowered)
	{
		ApplyPowerState(bPowered);
		PlayPowerSound(*this, bPowered ? PhotoAudio::EEvent::PowerPadOn : PhotoAudio::EEvent::PowerPadOff);
	}
}

void APhotoPowerPad::ApplyPowerState(bool bNewPowered)
{
	bIsPowered = bNewPowered;
	if (RimMaterial)
	{
		RimMaterial->BaseColor = bIsPowered
			? FVector4(0.16f, 0.92f, 0.48f, 1.0f)
			: FVector4(0.86f, 0.16f, 0.20f, 1.0f);
		RimMaterial->SyncLegacyStates();
	}
	NotifyTargets(bIsPowered);
}

void APhotoPowerPad::NotifyTargets(bool bNewPowered)
{
	UWorld* World = GetWorld();
	if (!World || PoweredTargetNames.IsEmpty())
		return;

	const FString SourceId = GetName() + "_" + std::to_string(GetUUID());
	for (ULevel* Level : World->GetLevels())
	{
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor))
				continue;
			const FString TargetName = Actor->GetName();
			bool bMatches = false;
			for (const FString& Name : PoweredTargetNames)
			{
				if (Name == TargetName)
				{
					bMatches = true;
					break;
				}
			}
			if (!bMatches)
				continue;

			if (auto* Exit = Cast<APhotoPuzzleExit>(Actor))
			{
				const bool bWasPowered = Exit->IsPowered();
				Exit->SetPowerSourceState(SourceId, bNewPowered);
				if (!bWasPowered && Exit->IsPowered())
					PlayPowerSound(*Exit, PhotoAudio::EEvent::PortalActivate);
			}
			else if (auto* Portal = Cast<APortalActor>(Actor))
			{
				const bool bWasOperational = Portal->IsOperational();
				Portal->SetPowerSourceState(SourceId, bNewPowered);
				if (!bWasOperational && Portal->IsOperational())
					PlayPowerSound(*Portal, PhotoAudio::EEvent::PortalActivate);
			}
			else if (auto* Door = Cast<APhotoPowerDoor>(Actor))
				Door->SetPowerSourceState(SourceId, bNewPowered);
			else if (auto* TV = Cast<APhotoTVActor>(Actor))
				TV->SetPowerSourceState(SourceId, bNewPowered);
		}
	}
}

// ============================================================================
// APhotoPowerDoor (09630.jpg)
// ============================================================================
APhotoPowerDoor::APhotoPowerDoor()
{
	PrimaryActorTick.bCanEverTick = true;

	DoorBox = CreateDefaultSubobject<UBoxComponent>("PowerDoorBox");
	SetRootComponent(DoorBox);
	DoorBox->BoxExtent = FVector(22.0f, 130.0f, 150.0f);
	DoorBox->SetMobility(EComponentMobility::Movable);
	DoorBox->SetCollisionProfileName(FName("BlockAll"));

	UStaticMesh* CustomMesh = UAssetManager::GetAssetByPath<UStaticMesh>("Models/PowerDoor/PowerDoor_Static.fbx.bin");
	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");

	DoorMesh = CreateDefaultSubobject<UStaticMeshComponent>("PowerDoorMesh");
	DoorMesh->SetupAttachment(DoorBox);
	DoorMesh->SetCollisionProfileName(FName("NoCollision"));
	if (CustomMesh)
	{
		DoorMesh->SetStaticMesh(CustomMesh);
		DoorMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -150.0f));
	}
	else
	{
		DoorMesh->SetStaticMesh(Cube);
		DoorMesh->SetRelativeScale3D(FVector(0.44f, 2.60f, 3.00f));
		if (UMaterial* DoorMat = MakeGimmickMat(FVector4(0.16f, 0.34f, 0.38f, 1.0f)))
			DoorMesh->SetMaterial(0, DoorMat);
	}

	IndicatorMesh = CreateDefaultSubobject<UStaticMeshComponent>("PowerDoorIndicator");
	IndicatorMesh->SetupAttachment(DoorBox);
	IndicatorMesh->SetRelativeLocation(FVector(0.0f, 0.0f, 120.0f));
	IndicatorMesh->SetRelativeScale3D(FVector(0.50f, 0.55f, 0.14f));
	IndicatorMesh->SetStaticMesh(Cube);
	IndicatorMesh->SetCollisionProfileName(FName("NoCollision"));
	IndicatorMaterial = MakeGimmickMat(FVector4(0.90f, 0.18f, 0.22f, 1.0f), EMaterialShadingModel::Unlit);
	if (IndicatorMaterial)
		IndicatorMesh->SetMaterial(0, IndicatorMaterial);
}

void APhotoPowerDoor::BeginPlay()
{
	Super::BeginPlay();
	ActivePowerSources.Reset();
	ClosedLocation = DoorBox ? DoorBox->GetWorldLocation() : FVector::ZeroVector;
	bLocationCached = true;
	OpenAlpha = 0.0f;
	RefreshState();
}

void APhotoPowerDoor::SetPowerSourceState(const FString& SourceName, bool bPowered)
{
	const bool bWasOpen = bIsOpen;
	const int32 Idx = ActivePowerSources.Find(SourceName);
	if (bPowered && Idx == INDEX_NONE)
		ActivePowerSources.Add(SourceName);
	else if (!bPowered && Idx != INDEX_NONE)
		ActivePowerSources.RemoveAt(Idx);
	RefreshState();
	if (bWasOpen != bIsOpen)
		PlayPowerSound(*this, bIsOpen ? PhotoAudio::EEvent::PowerDoorOpen : PhotoAudio::EEvent::PowerDoorClose);
}

void APhotoPowerDoor::RefreshState()
{
	bIsOpen = ActivePowerSources.Num() >= std::max(1, RequiredPowerSources);
	if (IndicatorMaterial)
	{
		IndicatorMaterial->BaseColor = bIsOpen
			? FVector4(0.16f, 0.92f, 0.48f, 1.0f)
			: FVector4(0.90f, 0.18f, 0.22f, 1.0f);
		IndicatorMaterial->SyncLegacyStates();
	}
}

void APhotoPowerDoor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bLocationCached || !DoorBox)
		return;
	const float Target = bIsOpen ? 1.0f : 0.0f;
	if (std::abs(OpenAlpha - Target) <= 0.001f)
		return;
	const float Step = std::clamp(DeltaTime, 0.0f, 0.1f) * std::max(OpenSpeed, 0.5f);
	OpenAlpha = (OpenAlpha < Target) ? std::min(Target, OpenAlpha + Step) : std::max(Target, OpenAlpha - Step);
	const float EasedAlpha = OpenAlpha * OpenAlpha * (3.0f - 2.0f * OpenAlpha);
	DoorBox->SetWorldLocation(ClosedLocation + OpenOffset * EasedAlpha, false);
}

// ============================================================================
// APhotoTVActor (04830.jpg, 08670.jpg)
// ============================================================================
APhotoTVActor::APhotoTVActor()
{
	RootBox = CreateDefaultSubobject<UBoxComponent>("TVBox");
	SetRootComponent(RootBox);
	RootBox->BoxExtent = GetCollisionHalfExtent();
	RootBox->SetMobility(EComponentMobility::Static);
	RootBox->SetCollisionProfileName(FName("BlockAll"));

	TVMesh = CreateDefaultSubobject<UStaticMeshComponent>("TVMesh");
	TVMesh->SetupAttachment(RootBox);
	TVMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -36.0f));
	TVMesh->SetCollisionProfileName(FName("NoCollision"));

	ScreenMesh = CreateDefaultSubobject<UStaticMeshComponent>("TVScreenMesh");
	ScreenMesh->SetupAttachment(RootBox);
	ScreenMesh->SetRelativeLocation(FVector(32.5f, 0.0f, 2.0f));
	ScreenMesh->SetRelativeScale3D(FVector(0.02f, 0.62f, 0.46f));
	ScreenMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	ScreenMesh->SetCollisionProfileName(FName("NoCollision"));
	ScreenMaterial = MakeGimmickMat(FVector4(0.06f, 0.07f, 0.09f, 1.0f), EMaterialShadingModel::Unlit);
	if (ScreenMaterial)
		ScreenMesh->SetMaterial(0, ScreenMaterial);
}

void APhotoTVActor::BeginPlay()
{
	Super::BeginPlay();
	ActivePowerSources.Reset();
	const char* MeshKey = bUseModernTV
		? "Models/Stage1Props/Prop_TVModern_Static.fbx.bin"
		: "Models/Stage1Props/Prop_TVVintage_Static.fbx.bin";
	if (UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(MeshKey))
		TVMesh->SetStaticMesh(Mesh);
	RefreshVisual();
}

void APhotoTVActor::SetPowerSourceState(const FString& SourceName, bool bPowered)
{
	const int32 Idx = ActivePowerSources.Find(SourceName);
	if (bPowered && Idx == INDEX_NONE)
		ActivePowerSources.Add(SourceName);
	else if (!bPowered && Idx != INDEX_NONE)
		ActivePowerSources.RemoveAt(Idx);
	RefreshVisual();
}

void APhotoTVActor::RefreshVisual()
{
	if (!ScreenMaterial)
		return;
	ScreenMaterial->BaseColor = IsPoweredOn()
		? FVector4(0.32f, 0.85f, 0.96f, 1.0f)
		: FVector4(0.05f, 0.06f, 0.08f, 1.0f);
	ScreenMaterial->SyncLegacyStates();
}

// ============================================================================
// AFixedCameraStandActor (05610.jpg)
// ============================================================================
// 기존 충돌 박스에 전용 카메라 메시와 잔여 필름 표시창을 부착한다.
AFixedCameraStandActor::AFixedCameraStandActor()
{
	RootBox = CreateDefaultSubobject<UBoxComponent>("FixedCamBox");
	SetRootComponent(RootBox);
	RootBox->BoxExtent = FVector(32.0f, 32.0f, 82.0f);
	RootBox->SetMobility(EComponentMobility::Static);
	RootBox->SetCollisionProfileName(FName("BlockAll"));

	auto* StandMesh = CreateDefaultSubobject<UStaticMeshComponent>("FixedCamModel");
	StandMesh->SetupAttachment(RootBox);
	StandMesh->SetCollisionProfileName(FName("NoCollision"));
	StandMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("FixedCameraStand"));

	const FVector2 SegmentOffsets[] = {{0, 4.3f}, {2, 2.2f}, {2, -2.2f}, {0, -4.3f}, {-2, -2.2f}, {-2, 2.2f}, {0, 0}};
	UMaterial* DisplayMaterial = MakeGimmickMat({1.0f, 0.67f, 0.21f, 1.0f}, EMaterialShadingModel::Unlit);
	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");
	for (int32 Digit = 0; Digit < 2; ++Digit)
	{
		for (int32 Segment = 0; Segment < 7; ++Segment)
		{
			auto* Light = CreateDefaultSubobject<UStaticMeshComponent>(
				FName("ShotDisplay" + std::to_string(Digit * 7 + Segment)));
			ShotDisplaySegments[Digit][Segment] = Light;
			Light->SetupAttachment(StandMesh);
			Light->SetCollisionProfileName(FName("NoCollision"));
			Light->SetCastShadow(false);
			Light->SetStaticMesh(Cube);
			Light->SetMaterial(0, DisplayMaterial);
			const FVector2& Offset = SegmentOffsets[Segment];
			Light->SetRelativeLocation({-23.0f, 5.0f + 6.0f * Digit + Offset.X, 70.0f + Offset.Y});
			const bool bHorizontal = Offset.X == 0.0f;
			Light->SetRelativeScale3D({0.003f, bHorizontal ? 0.035f : 0.009f, bHorizontal ? 0.009f : 0.031f});
		}
	}

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = "";
	Interactable->ActionLabel = "고정 카메라 촬영 (3장 남음)";
	Interactable->MaxInteractDistance = 300.0f;

	CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
}

// 씬의 MaxShots를 읽은 다음 에디터 표시창을 초기화한다.
void AFixedCameraStandActor::RegisterAllComponents()
{
	RefreshShotDisplay(HasBegunPlay() ? RemainingShots : MaxShots);
	Super::RegisterAllComponents();
}

// 디테일 패널에서 최대 촬영 횟수를 편집하면 표시창을 갱신한다.
void AFixedCameraStandActor::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);
	RefreshShotDisplay(HasBegunPlay() ? RemainingShots : MaxShots);
}

// 남은 촬영 횟수를 뒤쪽 표시창의 일곱 획 숫자로 표시한다.
void AFixedCameraStandActor::RefreshShotDisplay(int32 ShotCount)
{
	constexpr uint8 DigitMasks[] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};
	ShotCount = std::max(0, ShotCount);
	const uint8 Tens = ShotCount > 99 ? 0x40 : (ShotCount >= 10 ? DigitMasks[ShotCount / 10] : 0);
	const uint8 Ones = ShotCount > 99 ? 0x40 : DigitMasks[ShotCount % 10];
	for (int32 Segment = 0; Segment < 7; ++Segment)
	{
		ShotDisplaySegments[0][Segment]->SetVisibility((Tens & (1u << Segment)) != 0);
		ShotDisplaySegments[1][Segment]->SetVisibility((Ones & (1u << Segment)) != 0);
	}
}

void AFixedCameraStandActor::BeginPlay()
{
	Super::BeginPlay();
	RemainingShots = std::max(0, MaxShots);
	RefreshPrompt();
}

void AFixedCameraStandActor::ConsumeShot()
{
	if (RemainingShots > 0)
		--RemainingShots;
	RefreshPrompt();
}

void AFixedCameraStandActor::SetRemainingShots(int32 NewCount)
{
	RemainingShots = std::max(0, NewCount);
	RefreshPrompt();
}

void AFixedCameraStandActor::GetCaptureView(FVector& OutLocation, FRotator& OutRotation) const
{
	const FTransform T = RootBox
		? FTransform(RootBox->GetWorldRotation(), RootBox->GetWorldLocation(), RootBox->GetWorldScale3D())
		: FTransform();
	// RootBox 중심은 바닥+82이므로 바닥 기준으로 LensLocalOffset 적용
	const FVector FloorOrigin = T.Location - FVector(0.0f, 0.0f, 82.0f);
	OutLocation = FloorOrigin + T.Rotation.RotateVector(LensLocalOffset);
	const FQuat Rot = T.Rotation * LensLocalRotation.Quaternion();
	OutRotation = Rot.ToFRotator();
}

void AFixedCameraStandActor::RefreshPrompt()
{
	RefreshShotDisplay(RemainingShots);
	if (!Interactable)
		return;
	if (RemainingShots > 0)
	{
		Interactable->ActionLabel = "고정 카메라 촬영 (" + std::to_string(RemainingShots) + "장 남음)";
		Interactable->bInteractable = true;
	}
	else
	{
		Interactable->ActionLabel = "고정 카메라에 필름이 없습니다.";
		Interactable->bInteractable = false;
	}
}

// ============================================================================
// AInstantCameraPickupActor (07350.jpg)
// ============================================================================
AInstantCameraPickupActor::AInstantCameraPickupActor()
{
	RootBox = CreateDefaultSubobject<UBoxComponent>("InstantCamBox");
	SetRootComponent(RootBox);
	RootBox->BoxExtent = FVector(24.0f, 24.0f, 20.0f);
	RootBox->SetMobility(EComponentMobility::Static);
	RootBox->SetCollisionProfileName(FName("BlockAll"));

	CameraMesh = CreateDefaultSubobject<UStaticMeshComponent>("InstantCamMesh");
	CameraMesh->SetupAttachment(RootBox);
	CameraMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -18.0f));
	CameraMesh->SetRelativeScale3D(FVector(2.0f, 2.0f, 2.0f));
	CameraMesh->SetCollisionProfileName(FName("NoCollision"));
	if (UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>("Models/InstantCamera/InstantCamera_Static.fbx.bin"))
		CameraMesh->SetStaticMesh(Mesh);

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = "인스턴트 카메라";
	Interactable->ActionLabel = "줍기";
	Interactable->MaxInteractDistance = 300.0f;

	CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
}

void AInstantCameraPickupActor::BeginPlay()
{
	Super::BeginPlay();
	SetPickedUp(false);
}

void AInstantCameraPickupActor::SetPickedUp(bool bInPickedUp)
{
	bPickedUp = bInPickedUp;
	if (CameraMesh)
		CameraMesh->SetVisibility(!bPickedUp);
	if (RootBox)
		RootBox->SetCollisionEnabled(bPickedUp ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryAndPhysics);
	if (Interactable)
	{
		Interactable->SetHighlighted(false);
		Interactable->bInteractable = !bPickedUp;
	}
}

// ============================================================================
// AFilterMachineActor (07470.jpg)
// ============================================================================
AFilterMachineActor::AFilterMachineActor()
{
	RootBox = CreateDefaultSubobject<UBoxComponent>("FilterBox");
	SetRootComponent(RootBox);
	RootBox->BoxExtent = FVector(34.0f, 36.0f, 65.0f);
	RootBox->SetMobility(EComponentMobility::Static);
	RootBox->SetCollisionProfileName(FName("BlockAll"));

	UStaticMesh* CustomMesh = UAssetManager::GetAssetByPath<UStaticMesh>("Models/FilterMachine/FilterMachine_Static.fbx.bin");
	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");

	ConsoleMesh = CreateDefaultSubobject<UStaticMeshComponent>("FilterConsoleMesh");
	ConsoleMesh->SetupAttachment(RootBox);
	ConsoleMesh->SetCollisionProfileName(FName("NoCollision"));
	if (CustomMesh)
	{
		ConsoleMesh->SetStaticMesh(CustomMesh);
		ConsoleMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -65.0f));
	}
	else
	{
		ConsoleMesh->SetStaticMesh(Cube);
		ConsoleMesh->SetRelativeScale3D(FVector(0.62f, 0.68f, 1.30f));
		if (UMaterial* BodyMat = MakeGimmickMat(FVector4(0.86f, 0.88f, 0.90f, 1.0f)))
			ConsoleMesh->SetMaterial(0, BodyMat);
	}

	LensMesh = CreateDefaultSubobject<UStaticMeshComponent>("FilterLensMesh");
	LensMesh->SetupAttachment(RootBox);
	LensMesh->SetRelativeLocation(FVector(33.0f, 0.0f, 34.0f));
	LensMesh->SetRelativeScale3D(FVector(0.06f, 0.42f, 0.32f));
	LensMesh->SetStaticMesh(Cube);
	LensMesh->SetCollisionProfileName(FName("NoCollision"));
	LensMaterial = MakeGimmickMat(FVector4(0.95f, 0.95f, 0.95f, 1.0f), EMaterialShadingModel::Unlit);
	if (LensMaterial)
		LensMesh->SetMaterial(0, LensMaterial);

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = "";
	Interactable->ActionLabel = "사진 필터 전환 (기본)";
	Interactable->MaxInteractDistance = 300.0f;

	CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
}

void AFilterMachineActor::BeginPlay()
{
	Super::BeginPlay();
	SetDisplayedFilter(EMaterialRenderStyle::Default);
}

void AFilterMachineActor::SetDisplayedFilter(EMaterialRenderStyle Style)
{
	if (Interactable)
		Interactable->ActionLabel = FString("사진 필터 전환 (") + GetPhotoFilterLabel(Style) + ")";
	if (LensMaterial)
	{
		switch (Style)
		{
		case EMaterialRenderStyle::Grayscale: LensMaterial->BaseColor = FVector4(0.45f, 0.45f, 0.45f, 1.0f); break;
		case EMaterialRenderStyle::Sketch:    LensMaterial->BaseColor = FVector4(0.94f, 0.90f, 0.78f, 1.0f); break;
		case EMaterialRenderStyle::Painterly: LensMaterial->BaseColor = FVector4(0.92f, 0.56f, 0.24f, 1.0f); break;
		case EMaterialRenderStyle::PixelArt:  LensMaterial->BaseColor = FVector4(0.22f, 0.86f, 0.88f, 1.0f); break;
		default:                              LensMaterial->BaseColor = FVector4(0.95f, 0.96f, 0.98f, 1.0f); break;
		}
		LensMaterial->SyncLegacyStates();
	}
}

// ============================================================================
// AGramophoneActor (00150.jpg, s00510.jpg)
// ============================================================================
AGramophoneActor::AGramophoneActor()
{
	RootBox = CreateDefaultSubobject<UBoxComponent>("GramophoneBox");
	SetRootComponent(RootBox);
	RootBox->BoxExtent = FVector(34.0f, 34.0f, 78.0f);
	RootBox->SetMobility(EComponentMobility::Static);
	RootBox->SetCollisionProfileName(FName("BlockAll"));

	GramoMesh = CreateDefaultSubobject<UStaticMeshComponent>("GramophoneMesh");
	GramoMesh->SetupAttachment(RootBox);
	GramoMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -78.0f));
	GramoMesh->SetCollisionProfileName(FName("NoCollision"));
	if (UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>("Models/Gramophone/Gramophone_Static.fbx.bin"))
		GramoMesh->SetStaticMesh(Mesh);

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = "축음기";
	Interactable->ActionLabel = "듣기";
	Interactable->MaxInteractDistance = 300.0f;

	CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
}

void AGramophoneActor::BeginPlay()
{
	Super::BeginPlay();
	if (DialogueLines.IsEmpty())
		DialogueLines.Add("Every photo holds a piece of this world. Place it carefully.");
}

FString AGramophoneActor::GetFormattedSubtitle(int32 LineIndex) const
{
	if (LineIndex < 0 || LineIndex >= DialogueLines.Num())
		return {};
	if (SpeakerName.empty())
		return DialogueLines[LineIndex];
	return SpeakerName + ": " + DialogueLines[LineIndex];
}

// ============================================================================
// ASubtitleTriggerActor
// ============================================================================
ASubtitleTriggerActor::ASubtitleTriggerActor()
{
	TriggerBox = CreateDefaultSubobject<UBoxComponent>("TriggerBox");
	SetRootComponent(TriggerBox);
	TriggerBox->BoxExtent = FVector(150.0f, 150.0f, 150.0f);
	TriggerBox->SetMobility(EComponentMobility::Static);
	TriggerBox->SetCollisionProfileName(FName("NoCollision"));
	TriggerBox->bGenerateOverlapEvents = false;
}

bool ASubtitleTriggerActor::ContainsPoint(const FVector& Point) const
{
	const FBox Bounds = TriggerBox->CalcBounds();
	return Point.X >= Bounds.Min.X && Point.X <= Bounds.Max.X &&
		Point.Y >= Bounds.Min.Y && Point.Y <= Bounds.Max.Y &&
		Point.Z >= Bounds.Min.Z && Point.Z <= Bounds.Max.Z;
}

// ============================================================================
// ASeatChairActor ([E] 앉기 / 일어서기 — a_006, a_024, b_001~b_014)
// ============================================================================
ASeatChairActor::ASeatChairActor()
{
	RootBox = CreateDefaultSubobject<UBoxComponent>("SeatChairBox");
	SetRootComponent(RootBox);
	RootBox->BoxExtent = FVector(46.0f, 44.0f, 48.0f);
	RootBox->SetMobility(EComponentMobility::Static);
	RootBox->SetCollisionProfileName(FName("BlockAll"));

	ChairMesh = CreateDefaultSubobject<UStaticMeshComponent>("SeatChairMesh");
	ChairMesh->SetupAttachment(RootBox);
	ChairMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -48.0f));
	ChairMesh->SetCollisionProfileName(FName("NoCollision"));

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = "";
	Interactable->ActionLabel = "앉기";
	Interactable->MaxInteractDistance = 260.0f;

	CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");

	RefreshMesh();
}

void ASeatChairActor::PostConstruct()
{
	Super::PostConstruct();
	RefreshMesh();
}

void ASeatChairActor::BeginPlay()
{
	Super::BeginPlay();
	bSitDialoguePlayed = false;
	RefreshMesh();
}

void ASeatChairActor::RefreshMesh()
{
	if (!ChairMesh)
		return;
	if (!MeshPath.empty())
		if (UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(MeshPath))
			ChairMesh->SetStaticMesh(Mesh);
	ChairMesh->SetRelativeScale3D(MeshScale);
}

FVector ASeatChairActor::GetSeatedPawnLocation() const
{
	if (!RootBox)
		return GetActorLocation();
	const FQuat Rot = RootBox->GetWorldRotation().Quaternion();
	return RootBox->GetWorldLocation() + Rot.RotateVector(SeatLocalOffset);
}

FRotator ASeatChairActor::GetSeatedViewRotation() const
{
	if (!RootBox)
		return FRotator(0.0f, SeatLookYawOffset, 0.0f);
	const FRotator WorldRot = RootBox->GetWorldRotation();
	return FRotator(0.0f, WorldRot.Yaw + SeatLookYawOffset, 0.0f);
}

// ============================================================================
// AInspectablePropActor (메모·라디오 상호작용 — a_018, a_072~a_090)
// ============================================================================
AInspectablePropActor::AInspectablePropActor()
{
	RootBox = CreateDefaultSubobject<UBoxComponent>("InspectBox");
	SetRootComponent(RootBox);
	RootBox->BoxExtent = FVector(28.0f, 28.0f, 22.0f);
	RootBox->SetMobility(EComponentMobility::Static);
	RootBox->SetCollisionProfileName(FName("BlockAll"));

	PropMesh = CreateDefaultSubobject<UStaticMeshComponent>("InspectMesh");
	PropMesh->SetupAttachment(RootBox);
	PropMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -22.0f));
	PropMesh->SetCollisionProfileName(FName("NoCollision"));

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = DisplayName;
	Interactable->ActionLabel = ActionLabel;
	Interactable->MaxInteractDistance = 260.0f;

	CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
}

void AInspectablePropActor::PostConstruct()
{
	Super::PostConstruct();
	RefreshMesh();
}

void AInspectablePropActor::BeginPlay()
{
	Super::BeginPlay();
	RefreshMesh();
}

void AInspectablePropActor::RefreshMesh()
{
	if (PropMesh)
	{
		if (!MeshPath.empty())
		{
			if (UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(MeshPath))
				PropMesh->SetStaticMesh(Mesh);
			PropMesh->SetVisibility(true);
		}
		else
		{
			PropMesh->SetVisibility(false);
		}
		PropMesh->SetRelativeScale3D(MeshScale);
	}
	if (Interactable)
	{
		Interactable->ActionLabel = ActionLabel;
		Interactable->DisplayName = DisplayName;
	}
}
