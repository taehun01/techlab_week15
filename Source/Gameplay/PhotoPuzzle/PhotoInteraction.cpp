#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoInteraction.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Gameplay/PhotoPuzzle/PhotoCuttableComponent.h"

#include "Asset/AssetManager.h"
#include "Components/BoxComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Particles/ParticleSystem.h"
#include "Render/Material.h"
#include "Render/Texture2D.h"
#include "Serialization/Archive.h"
#include "Serialization/StructuredArchiveSlots.h"

#include <algorithm>

namespace
{
UMaterial* MakeSolidMaterial(const FVector4& Color, EMaterialShadingModel ShadingModel = EMaterialShadingModel::DefaultLit)
{
	const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	if (!Base)
		return nullptr;

	UMaterial* Material = UMaterial::CreateInstance(Base);
	Material->BaseColor = Color;
	Material->BlendMode = EMaterialBlendMode::Opaque;
	Material->ShadingModel = ShadingModel;
	Material->SyncLegacyStates();
	return Material;
}

FVector4 BlendHighlightColor(const FVector4& Source, const FVector4& Highlight)
{
	constexpr float Blend = 0.45f;
	constexpr float Boost = 1.25f;
	return FVector4(
		std::min(2.0f, (Source.X + (Highlight.X - Source.X) * Blend) * Boost),
		std::min(2.0f, (Source.Y + (Highlight.Y - Source.Y) * Blend) * Boost),
		std::min(2.0f, (Source.Z + (Highlight.Z - Source.Z) * Blend) * Boost),
		Source.W);
}
}

void UInteractableComponent::BeginPlay()
{
	Super::BeginPlay();
	EnsureDefaultCollisionCache();
}

void UInteractableComponent::EndPlay()
{
	ClearHighlight();
	HighlightSlots.Reset();
	DefaultCollisions.Reset();
	bDefaultCollisionCached = false;
	bPhysicsSuspended = false;
	bHeld = false;
	Super::EndPlay();
}

void UInteractableComponent::BuildHighlightCache()
{
	HighlightSlots.Reset();
	AActor* Owner = GetOwner();
	if (!Owner)
		return;

	for (UActorComponent* Component : Owner->GetComponents())
	{
		auto* Mesh = Cast<UStaticMeshComponent>(Component);
		if (!Mesh || Mesh->IsEditorIcon())
			continue;
		for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
		{
			UMaterial* Original = Mesh->GetMaterial(Slot);
			if (!Original)
				continue;
			UMaterial* Highlighted = UMaterial::CreateInstance(Original);
			Highlighted->BaseColor = BlendHighlightColor(Original->BaseColor, HighlightColor);
			Highlighted->SyncLegacyStates();
			HighlightSlots.Add({Mesh, Slot, Original, Highlighted});
		}
	}
}

void UInteractableComponent::SetHighlighted(bool bInHighlighted)
{
	if (bHighlighted == bInHighlighted)
		return;

	if (bInHighlighted)
	{
		if (HighlightSlots.IsEmpty())
			BuildHighlightCache();
		for (const FMaterialSlotBackup& Entry : HighlightSlots)
			if (Entry.Mesh && Entry.HighlightMaterial)
				Entry.Mesh->SetMaterial(Entry.Slot, Entry.HighlightMaterial);
		bHighlighted = true;
	}
	else
	{
		ClearHighlight();
	}
}

void UInteractableComponent::ClearHighlight()
{
	if (!bHighlighted)
		return;
	for (const FMaterialSlotBackup& Entry : HighlightSlots)
		if (Entry.Mesh && Entry.OriginalMaterial)
			Entry.Mesh->SetMaterial(Entry.Slot, Entry.OriginalMaterial);
	bHighlighted = false;
}

void UInteractableComponent::EnsureDefaultCollisionCache()
{
	if (bDefaultCollisionCached)
		return;
	bDefaultCollisionCached = true;
	DefaultCollisions.Reset();

	AActor* Owner = GetOwner();
	if (!Owner)
		return;

	for (UActorComponent* Component : Owner->GetComponents())
	{
		auto* Primitive = Cast<UPrimitiveComponent>(Component);
		if (!Primitive)
			continue;

		const ECollisionEnabled PrevCollision = Primitive->GetCollisionEnabled();
		const bool bPrevSim = Primitive->IsSimulatingPhysics() || Primitive->GetBodyInstance().bSimulatePhysics;
		if (PrevCollision == ECollisionEnabled::NoCollision && !bPrevSim)
			continue;
		DefaultCollisions.Add({Primitive, PrevCollision, bPrevSim});
	}
}

void UInteractableComponent::SetPhysicsSuspended(bool bSuspended)
{
	EnsureDefaultCollisionCache();
	if (bPhysicsSuspended == bSuspended)
		return;

	if (bSuspended)
	{
		for (const FCollisionBackup& Entry : DefaultCollisions)
		{
			if (!Entry.Primitive)
				continue;
			if (Entry.Primitive->IsSimulatingPhysics() || Entry.Primitive->GetBodyInstance().bSimulatePhysics)
				Entry.Primitive->SetSimulatePhysics(false);
			Entry.Primitive->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
		bPhysicsSuspended = true;
	}
	else
	{
		for (const FCollisionBackup& Entry : DefaultCollisions)
		{
			if (!Entry.Primitive)
				continue;
			Entry.Primitive->SetCollisionEnabled(Entry.CollisionEnabled);
			if (Entry.bSimulatePhysics)
			{
				Entry.Primitive->SetSimulatePhysics(true);
				Entry.Primitive->SetPhysicsLinearVelocity(FVector::ZeroVector);
				Entry.Primitive->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
				Entry.Primitive->WakeRigidBody();
			}
		}
		bPhysicsSuspended = false;
	}
}

void UInteractableComponent::BeginHold()
{
	if (bHeld)
		return;

	ClearHighlight();
	SetPhysicsSuspended(true);
	bHeld = true;
}

void UInteractableComponent::EndHold(const FTransform& DropTransform)
{
	if (!bHeld)
		return;

	AActor* Owner = GetOwner();
	if (Owner)
	{
		if (USceneComponent* Root = Owner->GetRootComponent())
			Root->SetWorldLocationAndRotation(DropTransform.Location, DropTransform.Rotation.ToFRotator(), false);
	}

	bHeld = false;
	SetPhysicsSuspended(false);
}

void UInteractableComponent::SetRewindSuspended(bool bSuspended)
{
	if (bSuspended)
	{
		ClearHighlight();
		SetPhysicsSuspended(true);
	}
	else if (!bHeld)
	{
		SetPhysicsSuspended(false);
	}
}

void UInteractableComponent::SyncHeldStateFromRewind(bool bInHeld)
{
	bHeld = bInHeld;
	if (bHeld)
		SetPhysicsSuspended(true);
}

FString UInteractableComponent::GetInteractPrompt() const
{
	if (Kind == EInteractableKind::PhotoPickup)
		return "[E] 사진 줍기";

	FString Action = ActionLabel;
	// 기존 씬에 저장된 영문 조작 이름도 HUD에서 한글로 표시한다.
	if (Action == "Pick up") Action = "줍기";
	else if (Action == "Listen" || Action == "Listen to") Action = "듣기";
	else if (Action == "Examine") Action = "살펴보기";
	else if (Action == "Read") Action = "읽기";
	else if (Action == "Sit") Action = "앉기";

	const FString Name = GetPromptDisplayName();
	if (Name.empty())
		return Action.empty() ? "[E] 상호작용" : "[E] " + Action;
	return "[E] " + Name + (Action.empty() ? "" : " " + Action);
}

// 현재 캠페인의 기존 씬에 저장된 영문 오브젝트 이름을 화면 표시용으로 바꾼다.
FString UInteractableComponent::GetPromptDisplayName() const
{
	if (DisplayName == "Battery") return "배터리";
	if (DisplayName == "Object") return "물건";
	if (DisplayName == "Instant Camera") return "인스턴트 카메라";
	if (DisplayName == "Gramophone") return "축음기";
	if (DisplayName == "Note") return "메모";
	if (DisplayName == "Sticky Notes") return "붙임 메모";
	if (DisplayName == "Retro Boombox") return "휴대용 라디오";
	return DisplayName;
}

APhotoPuzzleBattery::APhotoPuzzleBattery()
{
	Box = CreateDefaultSubobject<UBoxComponent>("BatteryBox");
	SetRootComponent(Box);
	Box->BoxExtent = FVector(22.0f, 22.0f, 26.0f);
	Box->SetMobility(EComponentMobility::Movable);
	Box->SetCollisionProfileName(FName("PhysicsActor"));
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	Box->SetSimulatePhysics(true);
	Box->SetEnableGravity(true);

	UStaticMesh* CustomMesh = UAssetManager::GetAssetByPath<UStaticMesh>("Models/Battery/Battery_Static.fbx.bin");
	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");

	BodyMesh = CreateDefaultSubobject<UStaticMeshComponent>("BatteryBody");
	BodyMesh->SetupAttachment(Box);
	BodyMesh->SetMobility(EComponentMobility::Movable);
	BodyMesh->SetCollisionProfileName(FName("NoCollision"));
	if (CustomMesh)
	{
		BodyMesh->SetStaticMesh(CustomMesh);
		BodyMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -26.0f));
	}
	else
	{
		// 원작 s01710.jpg 비율: 테라코타/로즈 방열 몸체 + 다크 슬레이트 상판 + 빨강/청록 단자 2개
		BodyMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -3.0f));
		BodyMesh->SetRelativeScale3D(FVector(0.42f, 0.42f, 0.44f));
		BodyMesh->SetStaticMesh(Cube);
		if (UMaterial* BodyMat = MakeSolidMaterial(FVector4(0.68f, 0.42f, 0.44f, 1.0f)))
			BodyMesh->SetMaterial(0, BodyMat);

		AccentBandMesh = CreateDefaultSubobject<UStaticMeshComponent>("BatteryChargeBand");
		AccentBandMesh->SetupAttachment(Box);
		AccentBandMesh->SetRelativeLocation(FVector(0.0f, 0.0f, 21.0f));
		AccentBandMesh->SetRelativeScale3D(FVector(0.46f, 0.46f, 0.08f));
		AccentBandMesh->SetStaticMesh(Cube);
		AccentBandMesh->SetCollisionProfileName(FName("NoCollision"));
		if (UMaterial* TopMat = MakeSolidMaterial(FVector4(0.18f, 0.21f, 0.25f, 1.0f)))
			AccentBandMesh->SetMaterial(0, TopMat);

		TerminalMesh = CreateDefaultSubobject<UStaticMeshComponent>("BatteryTerminalRed");
		TerminalMesh->SetupAttachment(Box);
		TerminalMesh->SetRelativeLocation(FVector(0.0f, -10.0f, 26.5f));
		TerminalMesh->SetRelativeScale3D(FVector(0.11f, 0.11f, 0.06f));
		TerminalMesh->SetStaticMesh(Cube);
		TerminalMesh->SetCollisionProfileName(FName("NoCollision"));
		if (UMaterial* RedMat = MakeSolidMaterial(FVector4(0.90f, 0.24f, 0.28f, 1.0f), EMaterialShadingModel::Unlit))
			TerminalMesh->SetMaterial(0, RedMat);

		TerminalMesh2 = CreateDefaultSubobject<UStaticMeshComponent>("BatteryTerminalCyan");
		TerminalMesh2->SetupAttachment(Box);
		TerminalMesh2->SetRelativeLocation(FVector(0.0f, 10.0f, 26.5f));
		TerminalMesh2->SetRelativeScale3D(FVector(0.11f, 0.11f, 0.06f));
		TerminalMesh2->SetStaticMesh(Cube);
		TerminalMesh2->SetCollisionProfileName(FName("NoCollision"));
		if (UMaterial* CyanMat = MakeSolidMaterial(FVector4(0.24f, 0.80f, 0.94f, 1.0f), EMaterialShadingModel::Unlit))
			TerminalMesh2->SetMaterial(0, CyanMat);
	}

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Holdable;
	Interactable->DisplayName = "배터리";
	Interactable->ActionLabel = "줍기";
	Interactable->HoldOffset = FVector(68.0f, 24.0f, -18.0f);

	Cuttable = CreateDefaultSubobject<UPhotoCuttableComponent>("PhotoCuttable");
	Cuttable->bCanBeCut = true;
	Cuttable->bCanBeCaptured = false;
	Cuttable->CutMode = EPhotoCutMode::SurfaceOnly;
	Cuttable->SetTargetMeshComponent(BodyMesh);

	DamagedParticles = CreateDefaultSubobject<UParticleSystemComponent>("BatteryDamagedFX");
	DamagedParticles->SetupAttachment(Box);
	DamagedParticles->SetRelativeLocation(FVector(0.0f, 0.0f, 12.0f));
	DamagedParticles->SetMobility(EComponentMobility::Movable);
	DamagedParticles->SetAutoActivate(false);
	DamagedParticles->SetVisibility(false);
}

void APhotoPuzzleBattery::BeginPlay()
{
	// Older scenes store a collision profile that still blocks the player capsule.
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	if (BodyMesh)
		BodyMesh->SetMobility(EComponentMobility::Movable);
	if (Cuttable)
	{
		Cuttable->bCanBeCut = true;
		Cuttable->bCanBeCaptured = false;
		Cuttable->CutMode = EPhotoCutMode::SurfaceOnly;
		Cuttable->SetTargetMeshComponent(BodyMesh);
		Cuttable->OnCutStateChanged = [this](bool bInCut, bool bInCompletelyRemoved)
		{
			OnCutStateChanged(bInCut, bInCompletelyRemoved);
		};
	}
	Super::BeginPlay();
}

void APhotoPuzzleBattery::OnCutStateChanged(bool bInCut, bool bInCompletelyRemoved)
{
	bDamaged = bInCut;
	bCompletelyRemoved = bInCompletelyRemoved;

	if (Interactable)
	{
		Interactable->bInteractable = !bCompletelyRemoved;
		Interactable->DisplayName = bDamaged ? "Broken Battery" : "Battery";
	}

	if (Box)
	{
		if (bCompletelyRemoved)
		{
			Box->SetSimulatePhysics(false);
			Box->SetCollisionProfileName(FName("NoCollision"));
		}
		else if (!Interactable || !Interactable->IsHeld())
		{
			Box->SetCollisionProfileName(FName("PhysicsActor"));
			Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
			Box->SetSimulatePhysics(true);
		}
	}

	for (UStaticMeshComponent* Extra : {AccentBandMesh, TerminalMesh, TerminalMesh2})
	{
		if (Extra)
			Extra->SetVisibility(!bDamaged && !bCompletelyRemoved);
	}

	if (DamagedParticles)
	{
		if (bDamaged && !bCompletelyRemoved)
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
}

void APhotoPuzzleBattery::SetGrayscale()
{
	if (bGrayscale)
		return;

	bGrayscale = true;
	for (UStaticMeshComponent* Mesh : {BodyMesh, AccentBandMesh, TerminalMesh, TerminalMesh2})
	{
		if (!Mesh)
			continue;
		for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
		{
			if (const UMaterial* Material = Mesh->GetMaterial(Slot))
			{
				UMaterial* Filtered = UMaterial::CreateInstance(Material);
				Filtered->RenderStyle = EMaterialRenderStyle::Grayscale;
				Mesh->SetMaterial(Slot, Filtered);
			}
		}
	}
}

APhotoPickupActor::APhotoPickupActor()
{
	Box = CreateDefaultSubobject<UBoxComponent>("PhotoPickupBox");
	SetRootComponent(Box);
	Box->BoxExtent = FVector(28.0f, 24.0f, 12.0f);
	Box->SetMobility(EComponentMobility::Movable);
	Box->SetCollisionProfileName(FName("BlockAllDynamic"));

	FrameMesh = CreateDefaultSubobject<UStaticMeshComponent>("PhotoFrameMesh");
	FrameMesh->SetupAttachment(Box);
	FrameMesh->SetRelativeScale3D(FVector(0.42f, 0.34f, 0.02f));
	FrameMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	FrameMesh->SetCollisionProfileName(FName("NoCollision"));
	if (UMaterial* PaperMat = MakeSolidMaterial(FVector4(0.95f, 0.94f, 0.90f, 1.0f)))
		FrameMesh->SetMaterial(0, PaperMat);

	PictureMesh = CreateDefaultSubobject<UStaticMeshComponent>("PhotoPictureMesh");
	PictureMesh->SetupAttachment(Box);
	// Plane의 +X가 이미지 가로(U), +Y가 위쪽(-V)이므로 아래 여백(-Y)을 남기고 위쪽으로 살짝 올린다.
	// 왼손 좌표계에서 +Z 위에서 내려다볼 때 좌우반전을 막기 위해 Pitch=180도로 -Z 정면이 위를 향하게 둔다.
	PictureMesh->SetRelativeLocation(FVector(0.0f, 2.2f, 1.15f));
	PictureMesh->SetRelativeRotation(FRotator(180.0f, 0.0f, 0.0f));
	PictureMesh->SetRelativeScale3D(FVector(0.36f, 0.24f, 1.0f));
	PictureMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Plane"));
	PictureMesh->SetCollisionProfileName(FName("NoCollision"));
	PictureMesh->bCastShadow = false;

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::PhotoPickup;
	Interactable->DisplayName = PhotoTitle;
	Interactable->ActionLabel = "줍기";
	Interactable->MaxInteractDistance = 320.0f;
}

void APhotoPickupActor::PostConstruct()
{
	Super::PostConstruct();
	bVisualDirty = true;
}

void APhotoPickupActor::PostDuplicate(bool bDuplicateForPIE)
{
	Super::PostDuplicate(bDuplicateForPIE);
	if (HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
		return;
	bVisualDirty = true;
	if (!bDuplicateForPIE)
		RefreshPhotoVisual();
}

void APhotoPickupActor::RegisterAllComponents()
{
	if (bVisualDirty && !HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
		RefreshPhotoVisual();
	Super::RegisterAllComponents();
}

void APhotoPickupActor::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);
	if (HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
		return;
	RefreshPhotoVisual();
}

void APhotoPickupActor::Serialize(FStructuredArchive::FRecord Record)
{
	Super::Serialize(Record);
	const FArchive& Ar = Record.GetUnderlyingArchive();
	if (Ar.IsLoading() && !Ar.HasAnyPortFlags(EPropertyPortFlags::PPF_Duplicate) &&
		!HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
	{
		bVisualDirty = true;
	}
}

void APhotoPickupActor::BeginPlay()
{
	Super::BeginPlay();
	bPickedUp = false;
	if (bCaptureFromScene)
		ResetPreCapturedPhoto();
	PendingCaptureFrames = (bCaptureFromScene && PhotoAssetPath.empty()) ? 2 : 0;
	RefreshPhotoVisual();
}

void APhotoPickupActor::EndPlay()
{
	PendingCaptureFrames = 0;
	ResetPreCapturedPhoto();
	if (PictureMaterial)
	{
		PictureMaterial->SetBaseColorTexture(nullptr);
		PictureMaterial->bInverseToneMap = false;
	}
	Super::EndPlay();
}

UTexture2D* APhotoPickupActor::GetPhotoTexture() const
{
	return CapturedSceneTexture ? CapturedSceneTexture.get() : LoadedTexture;
}

void APhotoPickupActor::SetPhotoAssetPath(const FString& InPath)
{
	PhotoAssetPath = PhotoAsset::NormalizeAssetPath(InPath);
	RefreshPhotoVisual();
}

void APhotoPickupActor::RefreshPhotoVisual()
{
	if (!PictureMesh || HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
		return;

	bVisualDirty = false;
	if (Interactable)
		Interactable->DisplayName = PhotoTitle;

	ResolvedThumbnailPath.clear();
	PhotoAspect = 1.5f;
	if (!PhotoAssetPath.empty())
	{
		FPhotoAssetMetadata Metadata;
		if (PhotoAsset::ReadMetadataFromFile(PhotoAssetPath, Metadata))
		{
			ResolvedThumbnailPath = Metadata.ThumbnailPath;
			PhotoAspect = Metadata.Aspect;
		}
		else
		{
			ResolvedThumbnailPath = PhotoAsset::DeriveThumbnailPath(PhotoAssetPath);
		}
	}
	else if (CapturedSceneTexture && CapturedSceneTexture->GetHeight() > 0)
	{
		PhotoAspect = static_cast<float>(CapturedSceneTexture->GetWidth()) /
			static_cast<float>(CapturedSceneTexture->GetHeight());
	}

	const float ClampedAspect = std::clamp(PhotoAspect, 0.6f, 2.2f);
	constexpr float BaseLongSide = 36.0f;
	const float PhotoW = ClampedAspect >= 1.0f ? BaseLongSide : BaseLongSide * ClampedAspect;
	const float PhotoH = ClampedAspect >= 1.0f ? BaseLongSide / ClampedAspect : BaseLongSide;
	constexpr float SideBorder = 3.0f;
	constexpr float TopBorder = 3.0f;
	constexpr float BottomBorder = 7.4f;
	const float FrameW = PhotoW + SideBorder * 2.0f;
	const float FrameH = PhotoH + TopBorder + BottomBorder;

	if (FrameMesh)
		FrameMesh->SetRelativeScale3D(FVector(FrameW / 100.0f, FrameH / 100.0f, 0.02f));
	PictureMesh->SetRelativeLocation(FVector(0.0f, (BottomBorder - TopBorder) * 0.5f, 1.15f));
	PictureMesh->SetRelativeRotation(FRotator(180.0f, 0.0f, 0.0f));
	PictureMesh->SetRelativeScale3D(FVector(PhotoW / 100.0f, PhotoH / 100.0f, 1.0f));
	if (Box)
		Box->BoxExtent = FVector(FrameW * 0.5f + 1.0f, FrameH * 0.5f + 1.0f, 4.0f);

	LoadedTexture = ResolvedThumbnailPath.empty()
		? nullptr
		: UAssetManager::Get().LoadTexture(ResolvedThumbnailPath, false);
	if (!PictureMaterial)
	{
		if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
		{
			PictureMaterial = UMaterial::CreateInstance(Base);
			PictureMaterial->BaseColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
			PictureMaterial->BlendMode = EMaterialBlendMode::Opaque;
			PictureMaterial->ShadingModel = EMaterialShadingModel::Unlit;
			PictureMaterial->bTwoSided = true;
			PictureMaterial->SyncLegacyStates();
		}
	}
	if (PictureMaterial)
	{
		UTexture2D* ActiveTex = CapturedSceneTexture ? CapturedSceneTexture.get() : LoadedTexture;
		PictureMaterial->SetBaseColorTexture(ActiveTex);
		PictureMaterial->bInverseToneMap = (CapturedSceneTexture != nullptr);
		PictureMaterial->SyncLegacyStates();
		PictureMesh->SetMaterial(0, PictureMaterial);
	}
}

void APhotoPickupActor::SetPickedUp(bool bInPickedUp)
{
	bPickedUp = bInPickedUp;
	if (Interactable)
	{
		if (bPickedUp)
			Interactable->SetHighlighted(false);
		Interactable->bInteractable = !bPickedUp;
	}
	if (USceneComponent* Root = GetRootComponent())
		Root->SetHiddenInGame(bPickedUp, true);
	SetActorEnableCollision(!bPickedUp);
	if (Box)
		Box->SetCollisionEnabled(bPickedUp ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryAndPhysics);
}

namespace PhotoInteraction
{
UInteractableComponent* Find(AActor* Actor)
{
	if (!Actor)
		return nullptr;
	for (UActorComponent* Component : Actor->GetComponents())
		if (auto* Interactable = Cast<UInteractableComponent>(Component))
			return Interactable;
	return nullptr;
}

const UInteractableComponent* Find(const AActor* Actor)
{
	if (!Actor)
		return nullptr;
	for (UActorComponent* Component : Actor->GetComponents())
		if (const auto* Interactable = Cast<UInteractableComponent>(Component))
			return Interactable;
	return nullptr;
}

bool CanInteract(const AActor* Actor)
{
	const UInteractableComponent* Interactable = Find(Actor);
	return Interactable && Interactable->bInteractable && !Interactable->IsHeld();
}
}
