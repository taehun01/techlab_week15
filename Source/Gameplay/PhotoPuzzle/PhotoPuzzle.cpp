#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "Gameplay/PhotoPuzzle/PhotoInteraction.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraModifier_Photo.h"
#include "Camera/PlayerCameraManager.h"
#include "Collision/Ray.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "Render/Material.h"
#include "Render/SceneView.h"
#include "Render/Texture2D.h"
#include "UI/Image.h"
#include "UI/TextBlock.h"
#include "UI/UserWidget.h"

#include <cmath>
#include <cstdio>

namespace
{
constexpr float PlacementGrid = 50.0f;
constexpr float RewindSampleInterval = 0.05f;
constexpr int32 MaxRewindSamples = 2400;
constexpr float InteractTraceDistance = 350.0f;
constexpr float HeldItemDropDistance = 105.0f;
constexpr float HeldItemLerpSpeed = 18.0f;

// CreatePlane(100)은 XY 평면(UV: +X=오른쪽, +Y=위)이므로 카메라 정면(+X 앞, +Y 오른쪽, +Z 위)을 향하게 세운다
FQuat MakePlaneFacingCameraQuat()
{
	return FQuat::MakeFromAxisAngle(FVector(0.0f, 1.0f, 0.0f), PI * 0.5f) *
		FQuat::MakeFromAxisAngle(FVector(0.0f, 0.0f, 1.0f), PI * 0.5f);
}

FVector GetActorHalfExtent(const AActor& Actor)
{
	if (const auto* Box = Cast<UBoxComponent>(Actor.GetRootComponent()))
		return Box->GetScaledBoxExtent();
	FBox Bounds;
	if (Actor.TryGetActorBounds(Bounds))
	{
		const FVector Half = (Bounds.Max - Bounds.Min) * 0.5f;
		if (Half.X > 1.0f && Half.Y > 1.0f && Half.Z > 1.0f)
			return Half;
	}
	return FVector(22.0f, 22.0f, 22.0f);
}

// 사진으로 덮어쓴 액터는 파괴하지 않고 숨기고 충돌을 끈다. 되감기 때 그대로 되살리기 위해서다
void SetOverwritten(AActor& Actor, bool bOverwritten)
{
	if (USceneComponent* Root = Actor.GetRootComponent())
		Root->SetHiddenInGame(bOverwritten, true);
	Actor.SetActorEnableCollision(!bOverwritten);
}

// 조각 하나가 겹친 액터를 어떻게 덮어쓰는지. 메시 슬라이싱의 EMeshSubtractResult와 같은 구분이다
enum class EPhotoOverwrite : uint8
{
	Removed,   // 조각 안에 완전히 들어감 → 통째로 지운다
	Partial,   // 일부만 겹침 (바닥 등) → 슬라이싱 전까지는 남기고 조각과 겹친다
};

// Box(조각 변환) + Extent(반크기) 안에 액터의 충돌 형상이 완전히 들어가는지 본다.
// 메시 슬라이싱이 들어오면 Partial 대신 SubtractVolumeFromClosedConvexMesh 결과로 바꾼다
EPhotoOverwrite ClassifyOverwrite(const AActor& Actor, const FTransform& Box, const FVector& Extent)
{
	constexpr float Tolerance = 0.5f;
	const FVector Half = Extent * Box.Scale.GetAbs() + FVector(Tolerance, Tolerance, Tolerance);
	const FQuat ToBox = Box.Rotation.Inverse();
	bool bAnyShape = false;
	for (UActorComponent* Component : Actor.GetComponents())
	{
		const auto* Primitive = Cast<UPrimitiveComponent>(Component);
		if (!Primitive || !Primitive->IsQueryCollisionEnabled())
			continue;
		bAnyShape = true;
		const FBox Local = Primitive->CalcLocalBounds();
		const FMatrix ToWorld = Primitive->GetWorldMatrix();
		for (int32 Corner = 0; Corner < 8; ++Corner)
		{
			const FVector Point((Corner & 1) ? Local.Max.X : Local.Min.X, (Corner & 2) ? Local.Max.Y : Local.Min.Y,
				(Corner & 4) ? Local.Max.Z : Local.Min.Z);
			const FVector InBox = ToBox.RotateVector(ToWorld.TransformPosition(Point) - Box.Location);
			if (std::fabs(InBox.X) > Half.X || std::fabs(InBox.Y) > Half.Y || std::fabs(InBox.Z) > Half.Z)
				return EPhotoOverwrite::Partial;
		}
	}
	return bAnyShape ? EPhotoOverwrite::Removed : EPhotoOverwrite::Partial;
}

float LerpAngle(float A, float B, float Alpha)
{
	float Delta = std::fmod(B - A, 360.0f);
	if (Delta > 180.0f) Delta -= 360.0f;
	else if (Delta < -180.0f) Delta += 360.0f;
	return A + Delta * Alpha;
}

struct FPhotoDefinition
{
	const char* ImagePath;
	const char* MeshPath;
	FTransform PlatformInPhoto;
};

const FPhotoDefinition& GetBridgePhoto()
{
	// Built-in Cube and PlatformBox are both 100 cm on each side before scaling.
	static const FPhotoDefinition Photo{
		"Content/PhotoPuzzle/BridgePhoto.png", "Cube",
		FTransform(FRotator(0, 0, 0), FVector(0, 0, -14), FVector(8.9f, 2.0f, 0.3f))};
	return Photo;
}

float Snap(float Value, float Grid)
{
	return std::round(Value / Grid) * Grid;
}

// AngleSnap <= 0 이면 각도를 끊지 않는다
float SnapAngle(float Degrees, float AngleSnap)
{
	return AngleSnap > 0.0f ? Snap(Degrees, AngleSnap) : Degrees;
}

// 사진 조각의 기준 좌표계. 찍을 때와 놓을 때 반드시 같은 함수로 만들어야
// "놓을 월드 행렬 = 조각의 앵커 상대 행렬 x 지금 앵커" 가 찍은 모양 그대로 재현된다
FTransform GetPhotoAnchor(const FVector& Eye, const FRotator& ViewRotation, bool bCaptured, float AngleSnap)
{
	if (!bCaptured)
	{
		// 준비된 사진(다리)은 레벨 설계에 맞춰 눈앞 바닥에 수평으로, 15도·격자 단위로 놓는다
		const float Yaw = ViewRotation.Yaw;
		const FVector Origin = Eye + FRotator(0, Yaw, 0).Quaternion().GetForwardVector() * 575.0f;
		return FTransform(FRotator(0, Snap(Yaw, 15.0f), 0).Quaternion(),
			FVector(Snap(Origin.X, PlacementGrid), Snap(Origin.Y, PlacementGrid), 0.0f));
	}

	// 찍은 사진은 카메라 시점(위치, pitch, yaw, roll) 그대로 따라간다.
	// 위치는 끊지 않는다. 끊으면 같은 시점에서도 사진 전체가 격자만큼 밀린다
	const FRotator Rotation(SnapAngle(ViewRotation.Pitch, AngleSnap), SnapAngle(ViewRotation.Yaw, AngleSnap),
		SnapAngle(ViewRotation.Roll, AngleSnap));
	return FTransform(Rotation.Quaternion(), Eye);
}

FTransform PlaceBox(const FTransform& Piece, const FTransform& Anchor)
{
	return FTransform(Anchor.Rotation * Piece.Rotation,
		Anchor.Location + Anchor.Rotation.RotateVector(Piece.Location), Piece.Scale);
}

UPrimitiveComponent* TracePhotoRay(UWorld& World, const FSceneView& View, const FVector& Point)
{
	const FVector Direction = (Point - View.ViewLocation).GetSafeNormal();
	const float Forward = FVector::Dot(Direction, View.ViewForward);
	if (Forward <= 0.0f)
		return nullptr;
	const FRay Ray{View.ViewLocation + Direction * (View.NearClip / Forward), Direction};
	FHitResult Hit;
	if (World.LineTraceSingle(Ray, Hit) && Hit.Distance <= (View.FarClip - View.NearClip) / Forward)
		return Hit.GetComponent();
	return nullptr;
}

bool HasVisiblePhotoSample(UWorld& World, const FSceneView& View, const FPhotoFrame& Frame,
	const UStaticMeshComponent& Mesh)
{
	const FBox Bounds = Mesh.CalcLocalBounds();
	const FVector Center = (Bounds.Min + Bounds.Max) * 0.5f;
	const FVector Extent = (Bounds.Max - Bounds.Min) * 0.45f;
	const FMatrix ToWorld = Mesh.GetWorldMatrix();
	// Include the center, corners, edges and faces, inset so grazing rays hit the mesh.
	for (int32 X = -1; X <= 1; ++X)
		for (int32 Y = -1; Y <= 1; ++Y)
			for (int32 Z = -1; Z <= 1; ++Z)
			{
				const FVector Point = ToWorld.TransformPosition(Center + FVector(X * Extent.X, Y * Extent.Y, Z * Extent.Z));
				const FVector4 Clip = View.ViewProjectionMatrix.TransformFVector4(FVector4(Point.X, Point.Y, Point.Z, 1));
				if (Clip.W <= 0 || Clip.Z < 0 || Clip.Z > Clip.W)
					continue;
				const float PixelX = (0.5f + 0.5f * Clip.X / Clip.W) * View.ViewRect.Width;
				const float PixelY = (0.5f - 0.5f * Clip.Y / Clip.W) * View.ViewRect.Height;
				if (PixelX >= Frame.X && PixelX < Frame.X + Frame.Width &&
					PixelY >= Frame.Y && PixelY < Frame.Y + Frame.Height &&
					TracePhotoRay(World, View, Point) == &Mesh)
					return true;
			}
	return false;
}

UMaterial* MakePhotoMaterial(const FVector4& Color, EMaterialBlendMode BlendMode)
{
	const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	if (!Base)
		return nullptr;

	UMaterial* Material = UMaterial::CreateInstance(Base);
	Material->BaseColor = Color;
	Material->BlendMode = BlendMode;
	Material->ShadingModel = EMaterialShadingModel::Unlit;
	Material->SyncLegacyStates();
	return Material;
}
}

void UPhotoPuzzleFrame::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;

	if (bShowCaptureFrame)
	{
		const auto Frame = FPhotoFrame::Centered(static_cast<uint32>(CachedRect.W), static_cast<uint32>(CachedRect.H),
			FPhotoCameraState::FrameHeightOnScreen, FPhotoCameraState::FilmAspect);
		const float Left = CachedRect.X + Frame.X;
		const float Top = CachedRect.Y + Frame.Y;
		const float Right = Left + Frame.Width;
		const float Bottom = Top + Frame.Height;
		const FLinearColor Color(1.0f, 1.0f, 1.0f, 0.65f * ParentOpacity);
		DrawList.AddLine(FVector2(Left, Top), FVector2(Right, Top), 2.0f, Color);
		DrawList.AddLine(FVector2(Right, Top), FVector2(Right, Bottom), 2.0f, Color);
		DrawList.AddLine(FVector2(Right, Bottom), FVector2(Left, Bottom), 2.0f, Color);
		DrawList.AddLine(FVector2(Left, Bottom), FVector2(Left, Top), 2.0f, Color);
	}

	if (bShowCrosshair)
	{
		const float CX = CachedRect.X + CachedRect.W * 0.5f;
		const float CY = CachedRect.Y + CachedRect.H * 0.5f;
		if (bInteractFocused)
		{
			const FLinearColor FocusColor(1.0f, 0.92f, 0.45f, 0.95f * ParentOpacity);
			const float Half = 7.0f;
			DrawList.AddLine(FVector2(CX - Half, CY - Half), FVector2(CX + Half, CY - Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX + Half, CY - Half), FVector2(CX + Half, CY + Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX + Half, CY + Half), FVector2(CX - Half, CY + Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX - Half, CY + Half), FVector2(CX - Half, CY - Half), 2.0f, FocusColor);
			DrawList.AddRect(FUIRect{CX - 2.0f, CY - 2.0f, 4.0f, 4.0f}, FocusColor);
		}
		else
		{
			const FLinearColor DotColor(1.0f, 1.0f, 1.0f, 0.75f * ParentOpacity);
			DrawList.AddRect(FUIRect{CX - 2.0f, CY - 2.0f, 4.0f, 4.0f}, DotColor);
		}
	}
}

APhotoPuzzleCharacter::APhotoPuzzleCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	SkeletalMeshComponent->SetCollisionProfileName(FName("NoCollision"));
	SkeletalMeshComponent->SetHiddenInGame(true);

	auto* Camera = CreateDefaultSubobject<UCameraComponent>("EyeCamera");
	Camera->SetupAttachment(CapsuleComponent);
	Camera->SetRelativeLocation(FVector(0.0f, 0.0f, 65.0f));
	Camera->SetExternalInputManaged(true);
	// Pitch belongs to the camera so the movement capsule stays upright.
	Camera->bUsePawnControlRotation = true;
}

void APhotoPuzzleCharacter::BeginPlay()
{
	Super::BeginPlay();
	StartLocation = GetActorLocation();
}

void APhotoPuzzleCharacter::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	auto* PC = Cast<APhotoPuzzlePlayerController>(GetWorld()->GetPlayerController());
	if (PC && PC->IsRewinding())
		return;
	if (GetActorLocation().Z < StartLocation.Z - 1000.0f)
	{
		if (PC && PC->StartAutoRewind())
			return;
		CharacterMovementComponent->StopMovementImmediately();
		CapsuleComponent->SetWorldLocation(StartLocation, false);
	}
}

APhotoPuzzlePlayerController::APhotoPuzzlePlayerController()
{
	SetShowMouseCursor(false);
	SetRootComponent(CreateDefaultSubobject<USceneComponent>("PhotoPlacementRoot"));
}

void APhotoPuzzlePlayerController::BeginPlay()
{
	Super::BeginPlay();
	ValidPreviewMaterial = MakePhotoMaterial(FVector4(0.04f, 0.9f, 0.7f, 0.57f), EMaterialBlendMode::Translucent);
	BlockedPreviewMaterial = MakePhotoMaterial(FVector4(1.0f, 0.12f, 0.08f, 0.57f), EMaterialBlendMode::Translucent);
	CreateHeldPhotoCard();

	bool bHasWorldPhotoPickup = false;
	if (UWorld* World = GetWorld())
	{
		for (ULevel* Level : World->GetLevels())
			for (AActor* Actor : Level->GetActors())
				if (Cast<APhotoPickupActor>(Actor))
				{
					bHasWorldPhotoPickup = true;
					break;
				}
	}
	if (!bHasWorldPhotoPickup)
		GrantStarterBridgePhoto(GetBridgePhoto().ImagePath);

	PhotoHUD = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(PhotoHUD);
	PhotoFrame = NewObject<UPhotoPuzzleFrame>(Canvas);
	PhotoFrame->Anchors = FVector4(0, 0, 1, 1);
	PhotoFrame->Offsets = FVector4(0, 0, 0, 0);
	PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Canvas->AddChild(PhotoFrame);

	PhotoImage = NewObject<UImage>(Canvas);
	PhotoImage->TexturePath = GetBridgePhoto().ImagePath;
	PhotoImage->OnLoaded();
	PhotoImage->Anchors = FVector4(1, 1, 1, 1);
	PhotoImage->Offsets = FVector4(-28, -74, 300, 188);
	PhotoImage->AlignmentX = 1;
	PhotoImage->AlignmentY = 1;
	PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
	Canvas->AddChild(PhotoImage);

	PhotoPrompt = NewObject<UTextBlock>(Canvas);
	PhotoPrompt->Anchors = FVector4(0.5f, 1, 0.5f, 1);
	PhotoPrompt->Offsets = FVector4(0, -28, 0, 0);
	PhotoPrompt->AlignmentX = 0.5f;
	PhotoPrompt->AlignmentY = 1;
	PhotoPrompt->FontSize = 24;
	Canvas->AddChild(PhotoPrompt);

	PhotoHUD->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	PhotoHUD->SetRootWidget(Canvas);
	PhotoHUD->SetOwningWorld(GetWorld());
	PhotoHUD->OnDestroyed = [this]() {
		PhotoHUD = nullptr;
		PhotoFrame = nullptr;
		PhotoImage = nullptr;
		PhotoPrompt = nullptr;
	};
	PhotoHUD->AddToViewport();
	if (!PhotoHUD->IsInViewport())
		PhotoHUD->Destroy();
}

void APhotoPuzzlePlayerController::EndPlay()
{
	ClearInteractionFocus();
	if (bRewinding)
		StopRewind();
	if (PhotoModifier.IsValid())
		PhotoModifier->CancelCapture();
	if (HeldPhotoPictureMaterial)
		HeldPhotoPictureMaterial->SetBaseColorTexture(nullptr);
	if (PhotoHUD)
		PhotoHUD->Destroy();
	HeldActor.Reset();
	HeldState = EHeldObjectState::None;
	bPhotoPlacementAiming = false;
	RewindSamples.Reset();
	RewindEvents.Reset();
	CapturedTexture.reset();
	Super::EndPlay();
}

void APhotoPuzzlePlayerController::CreateHeldPhotoCard()
{
	HeldPhotoRoot = Cast<USceneComponent>(AddComponent(USceneComponent::StaticClass(), NAME_None));
	HeldPhotoFrameMesh = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
	HeldPhotoFrameMesh->SetupAttachment(HeldPhotoRoot);
	HeldPhotoFrameMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	HeldPhotoFrameMesh->SetCollisionProfileName(FName("NoCollision"));
	HeldPhotoFrameMesh->bCastShadow = false;
	HeldPhotoFrameMesh->SetVisibility(false);
	if (UMaterial* PaperMat = MakePhotoMaterial(FVector4(0.95f, 0.94f, 0.90f, 1.0f), EMaterialBlendMode::Opaque))
		HeldPhotoFrameMesh->SetMaterial(0, PaperMat);

	HeldPhotoPictureMesh = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
	HeldPhotoPictureMesh->SetupAttachment(HeldPhotoRoot);
	HeldPhotoPictureMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Plane"));
	HeldPhotoPictureMesh->SetCollisionProfileName(FName("NoCollision"));
	HeldPhotoPictureMesh->bCastShadow = false;
	HeldPhotoPictureMesh->SetVisibility(false);

	if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
	{
		HeldPhotoPictureMaterial = UMaterial::CreateInstance(Base);
		HeldPhotoPictureMaterial->BaseColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
		HeldPhotoPictureMaterial->BlendMode = EMaterialBlendMode::Opaque;
		HeldPhotoPictureMaterial->ShadingModel = EMaterialShadingModel::Unlit;
		HeldPhotoPictureMaterial->bTwoSided = true;
		HeldPhotoPictureMaterial->SyncLegacyStates();
		HeldPhotoPictureMesh->SetMaterial(0, HeldPhotoPictureMaterial);
	}

	UpdateHeldPhotoVisual(nullptr, HeldPhotoAspect);
}

void APhotoPuzzlePlayerController::UpdateHeldPhotoVisual(UTexture2D* Texture, float Aspect)
{
	HeldPhotoAspect = std::clamp(Aspect, 0.6f, 2.2f);
	constexpr float PhotoWidth = 15.0f;
	const float PhotoHeight = PhotoWidth / HeldPhotoAspect;
	constexpr float SideBorder = 1.4f;
	constexpr float TopBorder = 1.4f;
	constexpr float BottomBorder = 3.6f;

	if (HeldPhotoFrameMesh)
	{
		const float FrameWidth = PhotoWidth + SideBorder * 2.0f;
		const float FrameHeight = PhotoHeight + TopBorder + BottomBorder;
		HeldPhotoFrameMesh->SetRelativeLocation(FVector(0.0f, 0.0f, (TopBorder - BottomBorder) * 0.5f));
		HeldPhotoFrameMesh->SetRelativeScale3D(FVector(0.008f, FrameWidth / 100.0f, FrameHeight / 100.0f));
	}
	if (HeldPhotoPictureMesh)
	{
		HeldPhotoPictureMesh->SetTransform(FTransform(
			MakePlaneFacingCameraQuat(),
			FVector(-0.55f, 0.0f, 0.0f),
			FVector(PhotoWidth / 100.0f, PhotoHeight / 100.0f, 1.0f)));
	}
	if (HeldPhotoPictureMaterial)
		HeldPhotoPictureMaterial->SetBaseColorTexture(Texture);
}

void APhotoPuzzlePlayerController::UpdateHeldPhotoTransform(APhotoPuzzleCharacter& Character)
{
	if (!HeldPhotoRoot)
		return;

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Right = CamQuat.GetRightVector();
	const FVector Up = CamQuat.GetUpVector();

	// 그냥 들고 있을 때는 우하단에, 좌클릭 홀드(배치 조준) 중에는 중앙 하단 앞으로 들어 올린다
	const FVector Location = bPhotoPlacementAiming
		? (View.Location + Forward * 34.0f + Up * -12.5f)
		: (View.Location + Forward * 36.0f + Right * 11.5f + Up * -9.5f);
	const FQuat HandTilt = bPhotoPlacementAiming
		? FRotator(4.0f, 0.0f, 0.0f).Quaternion()
		: FRotator(6.0f, -12.0f, -4.0f).Quaternion();
	HeldPhotoRoot->SetTransform(FTransform(CamQuat * HandTilt, Location, FVector(1.0f, 1.0f, 1.0f)));
}

void APhotoPuzzlePlayerController::GrantStarterBridgePhoto(const FString& ImagePath)
{
	PhotoPieces.Reset();
	FPhotoPuzzlePiece& Bridge = PhotoPieces.Emplace_GetRef();
	Bridge.Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(GetBridgePhoto().MeshPath);
	Bridge.Materials.Add(MakePhotoMaterial(FVector4(0.12f, 0.55f, 0.5f, 1), EMaterialBlendMode::Opaque));
	Bridge.BoxInPhoto = GetBridgePhoto().PlatformInPhoto;
	CapturedTexture.reset();
	StarterPhotoImagePath = ImagePath.empty() ? GetBridgePhoto().ImagePath : ImagePath;
	bHasPhoto = true;
	bPhotoUsed = false;
	bPhotoPreviewDirty = true;
	RebuildPreviews();

	UTexture2D* StarterTex = UAssetManager::Get().LoadTexture(StarterPhotoImagePath, false);
	UpdateHeldPhotoVisual(StarterTex, 300.0f / 188.0f);
}

void APhotoPuzzlePlayerController::SetPhotoHeld(bool bInHeld)
{
	if (bInHeld && (!bHasPhoto || bPhotoUsed || HeldState == EHeldObjectState::Item))
		return;

	bPhotoHeld = bInHeld;
	if (!bPhotoHeld)
		bPhotoPlacementAiming = false;
	if (bPhotoHeld)
	{
		HeldState = EHeldObjectState::Photo;
		if (bPhotoPreviewDirty)
		{
			RebuildPreviews();
			bPhotoPreviewDirty = false;
		}
	}
	else if (HeldState == EHeldObjectState::Photo)
	{
		HeldState = HeldActor.IsValid() ? EHeldObjectState::Item : EHeldObjectState::None;
	}
}

void APhotoPuzzlePlayerController::ClearInteractionFocus()
{
	if (FocusedInteractable.IsValid())
		FocusedInteractable->SetHighlighted(false);
	FocusedInteractable.Reset();
}

void APhotoPuzzlePlayerController::UpdateInteractionFocus(APhotoPuzzleCharacter& Character)
{
	// 배터리 등 월드 아이템을 이미 들고 있을 때는 다른 상호작용 타겟 하이라이트를 끈다
	if (HeldState == EHeldObjectState::Item)
	{
		ClearInteractionFocus();
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		ClearInteractionFocus();
		return;
	}

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FVector Start = View.Location;
	const FVector End = Start + View.Rotation.Quaternion().GetForwardVector() * InteractTraceDistance;

	FCollisionQueryParams Params(&Character);
	if (HeldActor.IsValid())
		Params.AddIgnoredActor(HeldActor.Get());

	FHitResult Hit;
	UInteractableComponent* NextFocus = nullptr;
	if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params))
	{
		if (AActor* HitActor = Hit.GetActor())
		{
			if (UInteractableComponent* Interactable = PhotoInteraction::Find(HitActor);
				Interactable && Interactable->bInteractable && !Interactable->IsHeld() &&
				Hit.Distance <= Interactable->MaxInteractDistance)
			{
				NextFocus = Interactable;
			}
		}
	}

	if (FocusedInteractable.Get() != NextFocus)
	{
		if (FocusedInteractable.IsValid())
			FocusedInteractable->SetHighlighted(false);
		FocusedInteractable = NextFocus;
		if (FocusedInteractable.IsValid())
			FocusedInteractable->SetHighlighted(true);
	}
}

void APhotoPuzzlePlayerController::TryPickUp(APhotoPuzzleCharacter& Character, AActor& Target, UInteractableComponent& Interactable)
{
	if (Interactable.Kind == EInteractableKind::Holdable)
	{
		if (bPhotoHeld)
			SetPhotoHeld(false);
		ClearInteractionFocus();

		Interactable.BeginHold();
		HeldActor = &Target;
		HeldState = EHeldObjectState::Item;
		bSnapHeldItem = false;
		KRS_LOG(Info, "[PhotoPuzzle] Picked up item: {}", Interactable.DisplayName);
		return;
	}

	if (Interactable.Kind == EInteractableKind::PhotoPickup)
	{
		auto* Pickup = Cast<APhotoPickupActor>(&Target);
		if (!Pickup || Pickup->IsPickedUp())
			return;
		ClearInteractionFocus();

		PushPhotoEvent({}, {}, Pickup);
		Pickup->SetPickedUp(true);
		if (Pickup->bUseStarterBridgePhoto)
			GrantStarterBridgePhoto(Pickup->ImagePath);
		else
		{
			StarterPhotoImagePath = Pickup->ImagePath;
			bHasPhoto = true;
			bPhotoUsed = false;
			UpdateHeldPhotoVisual(Pickup->GetPhotoTexture(), 300.0f / 188.0f);
		}
		CaptureStatus = "Picked up " + Pickup->PhotoTitle;
		SetPhotoHeld(true);
		KRS_LOG(Info, "[PhotoPuzzle] Picked up photo: {}", Pickup->PhotoTitle);
	}
}

void APhotoPuzzlePlayerController::UpdateHeldItem(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	AActor* Item = HeldActor.Get();
	if (!Item || !GetWorld() || GetWorld()->IsPendingDestroy(Item))
	{
		HeldActor.Reset();
		if (HeldState == EHeldObjectState::Item)
			HeldState = EHeldObjectState::None;
		return;
	}

	UInteractableComponent* Interactable = PhotoInteraction::Find(Item);
	USceneComponent* Root = Item->GetRootComponent();
	if (!Interactable || !Root)
		return;

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Right = CamQuat.GetRightVector();
	const FVector Up = CamQuat.GetUpVector();

	const FVector DesiredPos = View.Location + Forward * Interactable->HoldOffset.X +
		Right * Interactable->HoldOffset.Y + Up * Interactable->HoldOffset.Z;
	const FRotator TargetRot(
		Interactable->HoldRotation.Pitch,
		View.Rotation.Yaw + Interactable->HoldRotation.Yaw,
		Interactable->HoldRotation.Roll);
	const FQuat TargetQuat = TargetRot.Quaternion();

	// 벽에 가까이 붙었을 때 들고 있는 배터리가 벽을 뚫지 않도록 스윕으로 앞쪽으로 당긴다
	FVector SafePos = DesiredPos;
	const FVector HalfExtent = GetActorHalfExtent(*Item);
	FCollisionQueryParams Params(&Character);
	Params.AddIgnoredActor(Item);
	FHitResult SweepHit;
	if (GetWorld()->SweepSingleByChannel(SweepHit, View.Location, DesiredPos, TargetQuat, ECC_WorldStatic,
		FCollisionShape::MakeBox(HalfExtent * 0.9f), Params) && SweepHit.bBlockingHit)
	{
		const float PullBack = std::max(0.0f, SweepHit.Time - 0.05f);
		SafePos = View.Location + (DesiredPos - View.Location) * PullBack;
	}

	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	const float Alpha = bSnapHeldItem ? 1.0f : (1.0f - std::exp(-HeldItemLerpSpeed * Dt));
	bSnapHeldItem = false;

	const FVector CurrentPos = Root->GetWorldLocation();
	const FVector NextPos = CurrentPos + (SafePos - CurrentPos) * Alpha;
	Root->SetWorldLocationAndRotation(NextPos, TargetRot, false);
}

void APhotoPuzzlePlayerController::DropHeldItem(APhotoPuzzleCharacter& Character)
{
	AActor* Item = HeldActor.Get();
	if (!Item)
	{
		HeldState = EHeldObjectState::None;
		return;
	}

	UInteractableComponent* Interactable = PhotoInteraction::Find(Item);
	if (!Interactable)
	{
		HeldActor.Reset();
		HeldState = EHeldObjectState::None;
		return;
	}

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Up = CamQuat.GetUpVector();
	const FRotator DropRot(0.0f, View.Rotation.Yaw + Interactable->HoldRotation.Yaw, 0.0f);
	const FQuat DropQuat = DropRot.Quaternion();

	const FVector IdealDrop = View.Location + Forward * HeldItemDropDistance + Up * -12.0f;
	const FVector HalfExtent = GetActorHalfExtent(*Item);
	FCollisionQueryParams Params(&Character);
	Params.AddIgnoredActor(Item);

	FVector DropPos = IdealDrop;
	FHitResult SweepHit;
	if (GetWorld()->SweepSingleByChannel(SweepHit, View.Location, IdealDrop, DropQuat, ECC_WorldStatic,
		FCollisionShape::MakeBox(HalfExtent + FVector(2.0f, 2.0f, 2.0f)), Params) && SweepHit.bBlockingHit)
	{
		DropPos = SweepHit.bStartPenetrating
			? (View.Location + Forward * 45.0f)
			: (SweepHit.Location + SweepHit.ImpactNormal * 3.0f);
	}

	Interactable->EndHold(FTransform(DropQuat, DropPos, Item->GetActorScale3D()));
	KRS_LOG(Info, "[PhotoPuzzle] Dropped item: {}", Interactable->DisplayName);
	HeldActor.Reset();
	HeldState = EHeldObjectState::None;
}

void APhotoPuzzlePlayerController::OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame)
{
	bCapturePending = false;
	TSharedPtr<UTexture2D> NewTexture(Texture);
	if (!NewTexture)
	{
		CaptureStatus = "Capture failed";
		return;
	}

	UWorld& World = *GetWorld();
	TArray<FPhotoPuzzlePiece> Pieces;
	const FTransform Anchor = GetPhotoAnchor(View.ViewLocation, View.ViewRotation, true, PlacementAngleSnap);

	// Sample the crop itself for nearby boxes whose bounds extend beyond the frame.
	TArray<const UPrimitiveComponent*> FrameHits;
	const FMatrix InvViewProjection = View.ViewProjectionMatrix.Inverse();
	for (float Y : { 0.1f, 0.5f, 0.9f })
		for (float X : { 0.1f, 0.5f, 0.9f })
		{
			const float NdcX = 2.0f * (Frame.X + X * Frame.Width) / View.ViewRect.Width - 1.0f;
			const float NdcY = 1.0f - 2.0f * (Frame.Y + Y * Frame.Height) / View.ViewRect.Height;
			const FVector4 Point = InvViewProjection.TransformFVector4(FVector4(NdcX, NdcY, 0.5f, 1.0f));
			if (auto* Hit = TracePhotoRay(World, View, FVector(Point.X, Point.Y, Point.Z) / Point.W))
				FrameHits.AddUnique(Hit);
		}

	for (ULevel* Level : World.GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			auto* Platform = Cast<APhotoPuzzlePlatform>(Actor);
			// 촬영 면역(#5) 발판은 찍히지 않는다. 시야는 그대로 가리므로 뒤의 발판 가시성 판정에는 남는다
			if (!Platform || !Platform->bPhotoCaptureTarget || World.IsPendingDestroy(Platform) ||
				!PhotoProtection::CanCapture(Platform))
				continue;

			const UStaticMeshComponent& Mesh = Platform->GetMesh();
			const UBoxComponent& Box = Platform->GetBox();
			if (!Mesh.GetStaticMesh() || !Mesh.IsShown(true) ||
				(!FrameHits.Contains(&Mesh) && !HasVisiblePhotoSample(World, View, Frame, Mesh)))
				continue;

			FPhotoPuzzlePiece& Piece = Pieces.Emplace_GetRef();
			Piece.Mesh = Mesh.GetStaticMesh();
			Piece.BoxInPhoto = Box.GetTransform().GetRelativeTransform(Anchor);
			Piece.MeshInBox = Mesh.GetTransform();
			Piece.BoxExtent = Box.BoxExtent;
			Piece.bPhotoCaptureTarget = Platform->bPhotoCaptureTarget;
			for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
				Piece.Materials.Add(Mesh.GetMaterial(Slot));
		}

	if (Pieces.IsEmpty())
	{
		CaptureStatus = "No visible photo platform in frame";
		KRS_LOG(Info, "[PhotoPuzzle] No visible photo platform in frame");
		return;
	}

	PushPhotoEvent({});

	const float CapturedAspect = Frame.Height > 0 ? static_cast<float>(Frame.Width) / static_cast<float>(Frame.Height) : (300.0f / 188.0f);
	if (PhotoImage)
	{
		PhotoImage->SetTexture(NewTexture.get());
		PhotoImage->Offsets.Z = 300.0f * std::min(1.0f, CapturedAspect);
		PhotoImage->Offsets.W = PhotoImage->Offsets.Z / CapturedAspect;
	}
	CapturedTexture = std::move(NewTexture);
	StarterPhotoImagePath.clear();
	PhotoPieces = std::move(Pieces);
	bHasPhoto = true;
	bPhotoUsed = false;
	bPhotoPreviewDirty = true;
	UpdateHeldPhotoVisual(CapturedTexture.get(), CapturedAspect);
	CaptureStatus = "Photo captured";
	KRS_LOG(Info, "[PhotoPuzzle] Captured {} pieces", PhotoPieces.Num());
}

void APhotoPuzzlePlayerController::RebuildPreviews()
{
	for (UStaticMeshComponent* Preview : PlacementPreviews)
	{
		auto* Anchor = Preview->GetAttachParent();
		DestroyComponent(Preview);
		DestroyComponent(Anchor);
	}
	PlacementPreviews.Reset();

	for (const FPhotoPuzzlePiece& Piece : PhotoPieces)
	{
		auto* Anchor = Cast<USceneComponent>(AddComponent(USceneComponent::StaticClass(), NAME_None));
		auto* Preview = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
		Preview->SetupAttachment(Anchor);
		Preview->SetVisibility(false);
		Preview->SetCollisionProfileName(FName("NoCollision"));
		Preview->bCastShadow = false;
		Preview->SetTransform(Piece.MeshInBox);
		Preview->SetStaticMesh(Piece.Mesh);
		PlacementPreviews.Add(Preview);
	}
}

void APhotoPuzzlePlayerController::UpdatePlacement(APhotoPuzzleCharacter& Character)
{
	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FTransform Anchor = GetPhotoAnchor(View.Location, View.Rotation, CapturedTexture != nullptr, PlacementAngleSnap);
	// 겹치는 물체는 배치를 막지 않는다. 놓을 때 덮어쓰고(PlacePhoto), 덮어쓰기 면역(#5) 물체만 그대로 남는다
	bCanPlace = !PhotoPieces.IsEmpty();
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FPhotoPuzzlePiece& Piece = PhotoPieces[Index];
		const FTransform Box = PlaceBox(Piece.BoxInPhoto, Anchor);
		PlacementPreviews[Index]->GetAttachParent()->SetTransform(Box);
		if (!Piece.Mesh)
			bCanPlace = false;
	}

	UMaterial* Material = bCanPlace ? ValidPreviewMaterial : BlockedPreviewMaterial;
	for (UStaticMeshComponent* Preview : PlacementPreviews)
	{
		for (int32 Slot = 0; Slot < Preview->GetNumMaterials(); ++Slot)
			if (Preview->GetMaterial(Slot) != Material)
				Preview->SetMaterial(Slot, Material);
	}
}

void APhotoPuzzlePlayerController::PlacePhoto()
{
	UWorld& World = *GetWorld();

	// 조각 자리와 겹치는 물체를 모은다. 새 조각을 스폰하기 전에 찾아야 조각끼리 서로 지우지 않는다.
	// 덮어쓰기 면역(#5) 물체, 폰, 원래 안 보이는 물체(투명 차단벽 등)는 남긴다.
	// 조각 안에 완전히 들어간 물체만 지우고, 일부만 겹친 물체(바닥 등)는 남긴다
	TArray<AActor*> Overwritten;
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
		const FCollisionShape Shape = FCollisionShape::MakeBox(PhotoPieces[Index].BoxExtent * Box.Scale.GetAbs());
		TArray<FOverlapResult> Overlaps;
		World.OverlapMultiByChannel(Overlaps, Box.Location, Box.Rotation, ECC_WorldStatic, Shape, FCollisionQueryParams());
		for (const FOverlapResult& Overlap : Overlaps)
		{
			AActor* Actor = Overlap.GetActor();
			const USceneComponent* Root = Actor ? Actor->GetRootComponent() : nullptr;
			if (!Overlap.bBlockingHit || !Root || !Root->IsShown(true) || Cast<APawn>(Actor) ||
				World.IsPendingDestroy(Actor) || !PhotoProtection::CanOverwrite(Actor))
				continue;
			if (ClassifyOverwrite(*Actor, Box, PhotoPieces[Index].BoxExtent) == EPhotoOverwrite::Removed)
				Overwritten.AddUnique(Actor);
		}
	}

	// 스폰이 실패하면 아래에서 되돌린다
	for (AActor* Actor : Overwritten)
		SetOverwritten(*Actor, true);

	TArray<TWeakObjectPtr<AActor>> Placed;
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
		auto* Platform = World.SpawnActor<APhotoPuzzlePlatform>(NAME_None, &Box);
		if (!Platform)
		{
			for (const auto& Partial : Placed)
				if (Partial.IsValid())
					World.DestroyActor(Partial.Get());
			for (AActor* Actor : Overwritten)
				SetOverwritten(*Actor, false);
			return;
		}
		Platform->ApplyPhotoPiece(PhotoPieces[Index]);
		Placed.Add(Platform);
	}

	TArray<TWeakObjectPtr<AActor>> OverwrittenPtrs;
	for (AActor* Actor : Overwritten)
		OverwrittenPtrs.Add(Actor);
	PushPhotoEvent(std::move(Placed), std::move(OverwrittenPtrs));
	KRS_LOG(Info, "[PhotoPuzzle] Overwrote {} actors", Overwritten.Num());
	bPhotoUsed = true;
	SetPhotoHeld(false);
	KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces", RewindEvents[RewindEvents.Num() - 1].Spawned.Num());
}

bool APhotoPuzzlePlayerController::StartAutoRewind()
{
	if (!bRewindEnabled || RewindSamples.Num() < 2)
		return false;
	const float MinTime = RewindSamples[0].Time;
	const float Base = bHasGroundedSample ? LastGroundedTime : std::max(MinTime, RecordTime - 1.5f);
	return StartRewind(true, std::clamp(Base - 0.25f, MinTime, RecordTime));
}

void APhotoPuzzlePlayerController::SetRewindEnabled(bool bInEnabled)
{
	bRewindEnabled = bInEnabled;
	if (!bRewindEnabled && bRewinding)
		StopRewind();
}

void APhotoPuzzlePlayerController::PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned,
	TArray<TWeakObjectPtr<AActor>> Overwritten, APhotoPickupActor* PickedUpPhoto)
{
	FRewindPhotoEvent& Ev = RewindEvents.Emplace_GetRef();
	Ev.Time = RecordTime;
	Ev.Spawned = std::move(Spawned);
	Ev.Overwritten = std::move(Overwritten);
	Ev.PickedUpPhoto = PickedUpPhoto;
	Ev.Pieces = PhotoPieces;
	Ev.Texture = CapturedTexture;
	Ev.StarterImagePath = StarterPhotoImagePath;
	if (PhotoImage)
		Ev.ImageSize = FVector2(PhotoImage->Offsets.Z, PhotoImage->Offsets.W);
	Ev.Status = CaptureStatus;
	Ev.bHasPhoto = bHasPhoto;
	Ev.bHeld = bPhotoHeld;
	Ev.bUsed = bPhotoUsed;
}

void APhotoPuzzlePlayerController::ApplyPhotoEvent(const FRewindPhotoEvent& Ev)
{
	for (const auto& ActorPtr : Ev.Spawned)
		if (AActor* Actor = ActorPtr.Get(); Actor && !GetWorld()->IsPendingDestroy(Actor))
			GetWorld()->DestroyActor(Actor);
	for (const auto& ActorPtr : Ev.Overwritten)
		if (AActor* Actor = ActorPtr.Get(); Actor && !GetWorld()->IsPendingDestroy(Actor))
			SetOverwritten(*Actor, false);
	if (APhotoPickupActor* Picked = Ev.PickedUpPhoto.Get(); Picked && !GetWorld()->IsPendingDestroy(Picked))
		Picked->SetPickedUp(false);

	PhotoPieces = Ev.Pieces;
	CapturedTexture = Ev.Texture;
	StarterPhotoImagePath = Ev.StarterImagePath;
	CaptureStatus = Ev.Status;
	bHasPhoto = Ev.bHasPhoto;
	bPhotoHeld = Ev.bHeld;
	bPhotoPlacementAiming = false;
	bPhotoUsed = Ev.bUsed;
	bPhotoPreviewDirty = true;
	if (bPhotoHeld && !HeldActor.IsValid())
		HeldState = EHeldObjectState::Photo;
	else if (HeldState == EHeldObjectState::Photo && !bPhotoHeld)
		HeldState = HeldActor.IsValid() ? EHeldObjectState::Item : EHeldObjectState::None;

	if (CapturedTexture)
	{
		const float Aspect = Ev.ImageSize.Y > 1.0f ? (Ev.ImageSize.X / Ev.ImageSize.Y) : (300.0f / 188.0f);
		UpdateHeldPhotoVisual(CapturedTexture.get(), Aspect);
		if (PhotoImage)
		{
			PhotoImage->SetTexture(CapturedTexture.get());
			PhotoImage->Offsets.Z = Ev.ImageSize.X;
			PhotoImage->Offsets.W = Ev.ImageSize.Y;
		}
	}
	else if (bHasPhoto)
	{
		const FString Path = StarterPhotoImagePath.empty() ? GetBridgePhoto().ImagePath : StarterPhotoImagePath;
		UTexture2D* StarterTex = UAssetManager::Get().LoadTexture(Path, false);
		UpdateHeldPhotoVisual(StarterTex, 300.0f / 188.0f);
		if (PhotoImage)
		{
			PhotoImage->TexturePath = Path;
			PhotoImage->OnLoaded();
			PhotoImage->Offsets.Z = 300.0f;
			PhotoImage->Offsets.W = 188.0f;
		}
	}
	else
	{
		UpdateHeldPhotoVisual(nullptr, 300.0f / 188.0f);
	}
}

void APhotoPuzzlePlayerController::CaptureInteractables(TArray<FRewindInteractableState>& OutStates) const
{
	OutStates.Reset();
	UWorld* World = GetWorld();
	if (!World)
		return;

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor))
				continue;
			const UInteractableComponent* Interactable = PhotoInteraction::Find(Actor);
			if (!Interactable)
				continue;
			const auto* Pickup = Cast<APhotoPickupActor>(Actor);
			OutStates.Add({
				Actor,
				Actor->GetActorLocation(),
				Actor->GetActorRotation(),
				Interactable->IsHeld(),
				Pickup ? Pickup->IsPickedUp() : false
			});
		}
}

void APhotoPuzzlePlayerController::SetAllInteractablesRewindSuspended(bool bSuspended)
{
	UWorld* World = GetWorld();
	if (!World)
		return;

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor) || Cast<APhotoPickupActor>(Actor))
				continue;
			if (UInteractableComponent* Interactable = PhotoInteraction::Find(Actor))
				Interactable->SetRewindSuspended(bSuspended);
		}
}

void APhotoPuzzlePlayerController::RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const bool bGrounded = Character.CharacterMovementComponent->IsMovingOnGround();
	if (RewindSamples.IsEmpty())
	{
		FRewindSample& Initial = RewindSamples.Emplace_GetRef();
		Initial.Time = 0.0f;
		Initial.Location = Character.GetActorLocation();
		Initial.ControlRotation = ControlRotation;
		Initial.bGrounded = bGrounded;
		CaptureInteractables(Initial.Interactables);
		if (bGrounded) { LastGroundedTime = 0.0f; bHasGroundedSample = true; }
		return;
	}

	RecordTime += DeltaTime;
	SampleAccum += DeltaTime;
	if (bGrounded) { LastGroundedTime = RecordTime; bHasGroundedSample = true; }

	if (SampleAccum < RewindSampleInterval)
		return;
	SampleAccum = std::fmod(SampleAccum, RewindSampleInterval);

	FRewindSample& Sample = RewindSamples.Emplace_GetRef();
	Sample.Time = RecordTime;
	Sample.Location = Character.GetActorLocation();
	Sample.ControlRotation = ControlRotation;
	Sample.bGrounded = bGrounded;
	CaptureInteractables(Sample.Interactables);

	if (RewindSamples.Num() > MaxRewindSamples)
	{
		RewindSamples.RemoveAt(0, RewindSamples.Num() - MaxRewindSamples);
		int32 Drop = 0;
		while (Drop < RewindEvents.Num() && RewindEvents[Drop].Time < RewindSamples[0].Time)
			++Drop;
		if (Drop > 0)
			RewindEvents.RemoveAt(0, Drop);
	}
}

bool APhotoPuzzlePlayerController::StartRewind(bool bAuto, float TargetTime)
{
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bRewindEnabled || !Character || RewindSamples.IsEmpty())
		return false;

	if (bRewinding)
	{
		if (!bAuto) bAutoRewind = false;
		return true;
	}

	if (RecordTime - RewindSamples[RewindSamples.Num() - 1].Time > 0.001f)
	{
		FRewindSample& Tail = RewindSamples.Emplace_GetRef();
		Tail.Time = RecordTime;
		Tail.Location = Character->GetActorLocation();
		Tail.ControlRotation = ControlRotation;
		Tail.bGrounded = Character->CharacterMovementComponent->IsMovingOnGround();
		CaptureInteractables(Tail.Interactables);
	}
	if (RewindSamples.Num() < 2)
		return false;

	if (bCapturePending)
	{
		if (PhotoModifier.IsValid())
			PhotoModifier->CancelCapture();
		bCapturePending = false;
	}
	bPhotoPlacementAiming = false;
	ClearInteractionFocus();
	SetAllInteractablesRewindSuspended(true);

	bRewinding = true;
	bAutoRewind = bAuto;
	RewindTime = RecordTime;
	RewindTargetTime = std::clamp(TargetTime, RewindSamples[0].Time, RecordTime);
	RewindHoldTime = 0.0f;

	SetIgnoreMoveInput(true);
	SetIgnoreLookInput(true);
	Character->CharacterMovementComponent->StopMovementImmediately();
	Character->CharacterMovementComponent->SetComponentTickEnabled(false);
	return true;
}

void APhotoPuzzlePlayerController::TickRewind(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	RewindHoldTime += Dt;
	const float Speed = bAutoRewind ? 2.2f : std::min(5.0f, 1.5f + RewindHoldTime * 1.4f);
	const float MinTime = RewindSamples[0].Time;
	const float StopLimit = bAutoRewind ? std::max(MinTime, RewindTargetTime) : MinTime;

	RewindTime = std::max(StopLimit, RewindTime - Dt * Speed);
	const bool bAtStart = RewindTime <= MinTime + 1e-4f;

	while (!RewindEvents.IsEmpty() &&
		(bAtStart ? RewindEvents[RewindEvents.Num() - 1].Time >= RewindTime
		          : RewindEvents[RewindEvents.Num() - 1].Time > RewindTime))
	{
		FRewindPhotoEvent Ev = std::move(RewindEvents[RewindEvents.Num() - 1]);
		RewindEvents.Pop();
		ApplyPhotoEvent(Ev);
	}

	int32 Hi = RewindSamples.Num() - 1;
	while (Hi > 0 && RewindSamples[Hi - 1].Time >= RewindTime)
		--Hi;
	const int32 Lo = std::max(0, Hi - 1);
	const FRewindSample& A = RewindSamples[Lo];
	const FRewindSample& B = RewindSamples[Hi];
	const float Span = B.Time - A.Time;
	const float Alpha = (Lo != Hi && Span > 1e-5f) ? std::clamp((RewindTime - A.Time) / Span, 0.0f, 1.0f) : 0.0f;

	const FVector Loc = A.Location + (B.Location - A.Location) * Alpha;
	ControlRotation = FRotator(
		LerpAngle(A.ControlRotation.Pitch, B.ControlRotation.Pitch, Alpha),
		LerpAngle(A.ControlRotation.Yaw, B.ControlRotation.Yaw, Alpha), 0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(Loc, FRotator(0.0f, ControlRotation.Yaw, 0.0f), false);

	// 모든 상호작용 액터의 궤적(위치·회전·소지·픽업 상태)을 샘플 A~B 사이로 부드럽게 역재생한다
	AActor* RewoundHeldActor = nullptr;
	UWorld* World = GetWorld();
	for (int32 Index = 0; Index < A.Interactables.Num(); ++Index)
	{
		const FRewindInteractableState& SA = A.Interactables[Index];
		AActor* Actor = SA.Actor.Get();
		if (!Actor || !World || World->IsPendingDestroy(Actor))
			continue;

		const FRewindInteractableState* SB = nullptr;
		if (Index < B.Interactables.Num() && B.Interactables[Index].Actor.Get() == Actor)
		{
			SB = &B.Interactables[Index];
		}
		else
		{
			for (const FRewindInteractableState& Candidate : B.Interactables)
				if (Candidate.Actor.Get() == Actor)
				{
					SB = &Candidate;
					break;
				}
		}

		const FRewindInteractableState& Discrete = (SB && Alpha >= 0.5f) ? *SB : SA;
		if (USceneComponent* Root = Actor->GetRootComponent())
		{
			const FVector ItemLoc = SB ? (SA.Location + (SB->Location - SA.Location) * Alpha) : SA.Location;
			const FRotator ItemRot = SB
				? FRotator(
					LerpAngle(SA.Rotation.Pitch, SB->Rotation.Pitch, Alpha),
					LerpAngle(SA.Rotation.Yaw, SB->Rotation.Yaw, Alpha),
					LerpAngle(SA.Rotation.Roll, SB->Rotation.Roll, Alpha))
				: SA.Rotation;
			Root->SetWorldLocationAndRotation(ItemLoc, ItemRot, false);
		}

		if (auto* Pickup = Cast<APhotoPickupActor>(Actor))
		{
			Pickup->SetPickedUp(Discrete.bPickedUp);
		}
		else if (UInteractableComponent* Interactable = PhotoInteraction::Find(Actor))
		{
			Interactable->SyncHeldStateFromRewind(Discrete.bHeld);
			if (Discrete.bHeld)
				RewoundHeldActor = Actor;
		}
	}

	HeldActor = RewoundHeldActor;
	if (RewoundHeldActor)
	{
		HeldState = EHeldObjectState::Item;
		bPhotoHeld = false;
	}
	else
	{
		HeldState = bPhotoHeld ? EHeldObjectState::Photo : EHeldObjectState::None;
	}

	if (HeldPhotoFrameMesh)
		HeldPhotoFrameMesh->SetVisibility(false);
	if (HeldPhotoPictureMesh)
		HeldPhotoPictureMesh->SetVisibility(false);

	if (auto* PCM = GetCameraManager())
		PCM->VignetteIntensity += (0.55f - PCM->VignetteIntensity) * std::min(1.0f, Dt * 10.0f);

	if (PhotoHUD)
	{
		PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		char Buf[64];
		if (bAutoRewind)
			std::snprintf(Buf, sizeof(Buf), "<< AUTO REWIND");
		else
			std::snprintf(Buf, sizeof(Buf), "<< REWIND  %.1fx     Release R to resume", Speed);
		PhotoPrompt->SetText(Buf);
	}

	if (bAutoRewind && RewindTime <= StopLimit)
		StopRewind();
}

void APhotoPuzzlePlayerController::StopRewind()
{
	if (!bRewinding)
		return;

	int32 Keep = RewindSamples.Num();
	while (Keep > 1 && RewindSamples[Keep - 1].Time > RewindTime)
		--Keep;
	RewindSamples.SetNum(Keep);

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	const bool bGrounded = !RewindSamples.IsEmpty() && RewindSamples[RewindSamples.Num() - 1].bGrounded;
	if (Character && (RewindSamples.IsEmpty() || std::fabs(RewindSamples[RewindSamples.Num() - 1].Time - RewindTime) > 0.001f))
	{
		FRewindSample& EndSample = RewindSamples.Emplace_GetRef();
		EndSample.Time = RewindTime;
		EndSample.Location = Character->GetActorLocation();
		EndSample.ControlRotation = ControlRotation;
		EndSample.bGrounded = bGrounded;
		CaptureInteractables(EndSample.Interactables);
	}

	RecordTime = RewindTime;
	SampleAccum = 0.0f;
	bHasGroundedSample = false;
	for (int32 i = RewindSamples.Num() - 1; i >= 0; --i)
	{
		if (RewindSamples[i].bGrounded) { LastGroundedTime = RewindSamples[i].Time; bHasGroundedSample = true; break; }
	}

	bRewinding = false;
	bAutoRewind = false;
	SetIgnoreMoveInput(false);
	SetIgnoreLookInput(false);
	SetAllInteractablesRewindSuspended(false);
	if (Character)
	{
		Character->CharacterMovementComponent->StopMovementImmediately();
		Character->CharacterMovementComponent->SetMovementMode(bGrounded ? ECharacterMovementMode::Walking : ECharacterMovementMode::Falling);
		Character->CharacterMovementComponent->SetComponentTickEnabled(true);
	}
	if (auto* PCM = GetCameraManager())
		PCM->VignetteIntensity = 0.0f;
	if (bPhotoPreviewDirty)
	{
		RebuildPreviews();
		bPhotoPreviewDirty = false;
	}
}

void APhotoPuzzlePlayerController::ResetFrameInput()
{
	Super::ResetFrameInput();
	if (bRewinding && !bAutoRewind && !IsKeyDown(static_cast<int32>(EKeyCode::R)))
		StopRewind();
	if (bPhotoPlacementAiming && !IsKeyDown(static_cast<int32>(EKeyCode::LButton)))
		bPhotoPlacementAiming = false;
}

void APhotoPuzzlePlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (bRewinding && Character)
	{
		for (UStaticMeshComponent* Preview : PlacementPreviews)
			Preview->SetVisibility(false);
		TickRewind(*Character, DeltaTime);
		return;
	}
	if (Character)
	{
		RecordRewindSample(*Character, DeltaTime);
		UpdateInteractionFocus(*Character);
		if (HeldState == EHeldObjectState::Item)
			UpdateHeldItem(*Character, DeltaTime);
	}

	const bool bHoldingPhotoNow = HeldState == EHeldObjectState::Photo && bPhotoHeld && Character;
	const bool bShowPlacementPreview = bHoldingPhotoNow && bPhotoPlacementAiming;
	if (bHoldingPhotoNow)
		UpdateHeldPhotoTransform(*Character);
	if (bShowPlacementPreview)
		UpdatePlacement(*Character);
	for (UStaticMeshComponent* Preview : PlacementPreviews)
		Preview->SetVisibility(bShowPlacementPreview);
	if (HeldPhotoFrameMesh)
		HeldPhotoFrameMesh->SetVisibility(bHoldingPhotoNow);
	if (HeldPhotoPictureMesh)
		HeldPhotoPictureMesh->SetVisibility(bHoldingPhotoNow);

	if (!PhotoHUD)
		return;

	PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	PhotoFrame->bShowCaptureFrame = HeldState == EHeldObjectState::None;
	PhotoFrame->bShowCrosshair = !bShowPlacementPreview;
	PhotoFrame->bInteractFocused = !bShowPlacementPreview && FocusedInteractable.IsValid();
	PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);

	if (bCapturePending)
	{
		PhotoPrompt->SetText("Taking photo...");
	}
	else if (bShowPlacementPreview && bCanPlace)
	{
		PhotoPrompt->SetText("[Release LMB] Place photo     [RMB / Q] Cancel");
	}
	else if (bShowPlacementPreview)
	{
		PhotoPrompt->SetText("Cannot place this photo     [RMB / Q] Cancel");
	}
	else if (FocusedInteractable.IsValid())
	{
		FString Prompt = FocusedInteractable->GetInteractPrompt();
		if (bHoldingPhotoNow)
			Prompt += "     [Hold LMB] Aim & place photo     [Q / RMB] Put photo away";
		else if (bHasPhoto && !bPhotoUsed)
			Prompt += "     [Q / RMB] Hold photo     [F] Take photo";
		else
			Prompt += "     [F] Take photo     Hold R  Rewind";
		PhotoPrompt->SetText(Prompt);
	}
	else if (HeldState == EHeldObjectState::Item && HeldActor.IsValid())
	{
		const UInteractableComponent* HeldInteractable = PhotoInteraction::Find(HeldActor.Get());
		const FString Name = HeldInteractable ? HeldInteractable->DisplayName : "Object";
		PhotoPrompt->SetText("[E] Drop " + Name + "     Hold R  Rewind");
	}
	else if (bHoldingPhotoNow)
	{
		PhotoPrompt->SetText("[Hold LMB] Aim & place photo     [Q / RMB] Put photo away     Hold R  Rewind");
	}
	else if (bPhotoUsed)
	{
		PhotoPrompt->SetText("Cross to the exit     [F] Take another photo     Hold R  Rewind");
	}
	else if (bHasPhoto)
	{
		if (!CaptureStatus.empty())
			PhotoPrompt->SetText(CaptureStatus + "     [Q / RMB] Hold photo     [F] Take photo     Hold R  Rewind");
		else
			PhotoPrompt->SetText("[Q / RMB] Hold photo     [F] Take photo     Hold R  Rewind");
	}
	else if (!CaptureStatus.empty())
	{
		PhotoPrompt->SetText(CaptureStatus + "     [F] Take photo     Hold R  Rewind");
	}
	else
	{
		PhotoPrompt->SetText("Look at an object and press [E]     [F] Take photo     Hold R  Rewind");
	}
}

void APhotoPuzzlePlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	const bool bPressed = bDown && !IsKeyDown(Key);
	const bool bReleased = !bDown && IsKeyDown(Key);
	Super::InputKey(Key, bDown, ViewportPosition);

	if (Key == static_cast<int32>(EKeyCode::R))
	{
		if (bPressed && !GetWorld()->IsPaused() && !RewindSamples.IsEmpty())
			StartRewind(false, RewindSamples[0].Time);
		else if (bReleased && !bAutoRewind)
			StopRewind();
		return;
	}

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!Character || GetWorld()->IsPaused() || bRewinding)
		return;

	if (Key == static_cast<int32>(EKeyCode::LButton))
	{
		if (bPressed && HeldState == EHeldObjectState::Photo && bPhotoHeld && !bCapturePending)
		{
			bPhotoPlacementAiming = true;
		}
		else if (bReleased && bPhotoPlacementAiming)
		{
			bPhotoPlacementAiming = false;
			if (HeldState == EHeldObjectState::Photo && bPhotoHeld)
			{
				UpdatePlacement(*Character);
				if (bCanPlace)
					PlacePhoto();
			}
		}
		return;
	}

	if (!bPressed)
		return;

	if (Key == static_cast<int32>(EKeyCode::Space))
	{
		Character->Jump();
	}
	else if (Key == static_cast<int32>(EKeyCode::E) && !bCapturePending && !bPhotoPlacementAiming)
	{
		if (HeldState == EHeldObjectState::Item)
		{
			DropHeldItem(*Character);
		}
		else if (FocusedInteractable.IsValid())
		{
			if (AActor* Target = FocusedInteractable->GetOwner())
				TryPickUp(*Character, *Target, *FocusedInteractable);
		}
	}
	else if (Key == static_cast<int32>(EKeyCode::Q) || Key == static_cast<int32>(EKeyCode::RButton))
	{
		if (bPhotoPlacementAiming)
			bPhotoPlacementAiming = false;
		else if (HeldState != EHeldObjectState::Item && bHasPhoto && !bPhotoUsed && !bCapturePending)
			SetPhotoHeld(!bPhotoHeld);
	}
	else if (Key == static_cast<int32>(EKeyCode::F) && HeldState == EHeldObjectState::None && !bCapturePending)
	{
		auto* CameraManager = GetCameraManager();
		if (!CameraManager || CameraManager->GetViewTarget().Target.Get() != Character || CameraManager->IsBlending())
			return;
		if (!PhotoModifier.IsValid())
		{
			auto* Modifier = NewObject<UCameraModifier_Photo>(CameraManager);
			CameraManager->AddCameraModifier(Modifier);
			PhotoModifier = Modifier;
		}
		bCapturePending = true;
		PhotoModifier->RequestPuzzleCapture([this](UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame) {
			OnPhotoCaptured(Texture, View, Frame);
		});
	}
}

APhotoPuzzleGameMode::APhotoPuzzleGameMode()
{
	DefaultPawnClass = APhotoPuzzleCharacter::StaticClass();
	PlayerControllerClass = APhotoPuzzlePlayerController::StaticClass();
}

APhotoPuzzlePlatform::APhotoPuzzlePlatform()
{
	Box = CreateDefaultSubobject<UBoxComponent>("PlatformBox");
	SetRootComponent(Box);
	Box->SetMobility(EComponentMobility::Static);
	Box->SetCollisionProfileName(FName("BlockAll"));
	Box->bGenerateOverlapEvents = false;

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>("PlatformMesh");
	Mesh->SetupAttachment(Box);
	Mesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	Mesh->SetCollisionProfileName(FName("NoCollision"));
}

void APhotoPuzzlePlatform::ApplyPhotoPiece(const FPhotoPuzzlePiece& Piece)
{
	if (Box->BoxExtent != Piece.BoxExtent)
	{
		Box->BoxExtent = Piece.BoxExtent;
		Box->RecreatePhysicsState();
	}
	Mesh->SetTransform(Piece.MeshInBox);
	Mesh->SetStaticMesh(Piece.Mesh);
	for (int32 Slot = 0; Slot < Piece.Materials.Num(); ++Slot)
		Mesh->SetMaterial(Slot, Piece.Materials[Slot]);
	// 놓은 발판도 원본처럼 다시 찍힐 수 있게 한다 (생성 기본값은 false)
	bPhotoCaptureTarget = Piece.bPhotoCaptureTarget;
}

APhotoPuzzleExit::APhotoPuzzleExit()
{
	auto* Box = CreateDefaultSubobject<UBoxComponent>("ExitBox");
	SetRootComponent(Box);
	Box->BoxExtent = FVector(65.0f, 120.0f, 120.0f);
	Box->SetCollisionProfileName(FName("Trigger"));
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);

	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");
	UMaterial* MarkerMaterial = nullptr;
	if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
	{
		MarkerMaterial = UMaterial::CreateInstance(Base);
		MarkerMaterial->BaseColor = FVector4(0.1f, 0.85f, 0.65f, 1.0f);
		MarkerMaterial->ShadingModel = EMaterialShadingModel::Unlit;
	}
	const auto AddMarker = [&](const char* Name, const FVector& Location, const FVector& Scale)
	{
		auto* Mesh = CreateDefaultSubobject<UStaticMeshComponent>(Name);
		Mesh->SetupAttachment(Box);
		Mesh->SetRelativeLocation(Location);
		Mesh->SetRelativeScale3D(Scale);
		Mesh->SetStaticMesh(Cube);
		Mesh->SetMaterial(0, MarkerMaterial);
		Mesh->SetCollisionProfileName(FName("NoCollision"));
	};
	AddMarker("LeftPost", FVector(0, -130, 5), FVector(0.3f, 0.2f, 2.5f));
	AddMarker("RightPost", FVector(0, 130, 5), FVector(0.3f, 0.2f, 2.5f));
	AddMarker("Lintel", FVector(0, 0, 140), FVector(0.3f, 2.8f, 0.2f));

	// 텔레포터(출구)는 찍히지도, 사진으로 덮여 지워지지도 않는다 (#5). 이미 눈에 띄는 색이라 보호 색은 입히지 않는다
	auto* Protection = CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
	Protection->bShowProtectedLook = false;
}

void APhotoPuzzleExit::BeginPlay()
{
	Super::BeginPlay();
	bReached = false;
	Cast<UBoxComponent>(GetRootComponent())->OnComponentBeginOverlap.AddDynamic(this, &APhotoPuzzleExit::HandleBeginOverlap);
}

void APhotoPuzzleExit::EndPlay()
{
	Cast<UBoxComponent>(GetRootComponent())->OnComponentBeginOverlap.RemoveAll(this);
	Super::EndPlay();
}

void APhotoPuzzleExit::HandleBeginOverlap(UPrimitiveComponent*, AActor* OtherActor, UPrimitiveComponent* OtherComponent)
{
	UWorld* World = GetWorld();
	APawn* Player = World->GetPlayerPawn();
	if (bReached || !Player || OtherActor != Player || OtherComponent != Player->GetRootComponent())
		return;
	bReached = true;
	if (auto* PC = Cast<APhotoPuzzlePlayerController>(World->GetPlayerController()))
		PC->SetRewindEnabled(false);
	KRS_LOG(Info, "[PhotoPuzzle] Exit reached");

	auto* Notice = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(Notice);
	auto* Message = NewObject<UTextBlock>(Canvas);
	Message->SetText("Exit reached");
	Message->Anchors = FVector4(0.5f, 0.0f, 0.5f, 0.0f);
	Message->Offsets = FVector4(0.0f, 60.0f, 0.0f, 0.0f);
	Message->AlignmentX = 0.5f;
	Notice->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Canvas->AddChild(Message);
	Notice->SetRootWidget(Canvas);
	Notice->SetOwningWorld(World);
	Notice->AddToViewport();
	if (!Notice->IsInViewport())
		Notice->Destroy();
}
