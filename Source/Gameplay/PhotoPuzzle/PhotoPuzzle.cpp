#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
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
	FPhotoPuzzlePiece& Bridge = PhotoPieces.Emplace_GetRef();
	Bridge.Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(GetBridgePhoto().MeshPath);
	Bridge.Materials.Add(MakePhotoMaterial(FVector4(0.12f, 0.55f, 0.5f, 1), EMaterialBlendMode::Opaque));
	Bridge.BoxInPhoto = GetBridgePhoto().PlatformInPhoto;
	RebuildPreviews();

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
	if (bRewinding)
		StopRewind();
	if (PhotoModifier.IsValid())
		PhotoModifier->CancelCapture();
	if (PhotoHUD)
		PhotoHUD->Destroy();
	RewindSamples.Reset();
	RewindEvents.Reset();
	CapturedTexture.reset();
	Super::EndPlay();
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
			Piece.Mobility = Box.GetMobility();
			Piece.BodySettings = std::make_shared<FBodyInstance>();
			Piece.BodySettings->CopyBodyInstancePropertiesFrom(Box.GetBodyInstance());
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

	if (PhotoImage)
	{
		PhotoImage->SetTexture(NewTexture.get());
		PhotoImage->Offsets.Z = 300.0f * std::min(1.0f, static_cast<float>(Frame.Width) / Frame.Height);
		PhotoImage->Offsets.W = PhotoImage->Offsets.Z * Frame.Height / Frame.Width;
	}
	CapturedTexture = std::move(NewTexture);
	PhotoPieces = std::move(Pieces);
	bPhotoUsed = false;
	bPhotoPreviewDirty = true;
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
	bPhotoHeld = false;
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

void APhotoPuzzlePlayerController::PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned, TArray<TWeakObjectPtr<AActor>> Overwritten)
{
	FRewindPhotoEvent& Ev = RewindEvents.Emplace_GetRef();
	Ev.Time = RecordTime;
	Ev.Spawned = std::move(Spawned);
	Ev.Overwritten = std::move(Overwritten);
	Ev.Pieces = PhotoPieces;
	Ev.Texture = CapturedTexture;
	if (PhotoImage)
		Ev.ImageSize = FVector2(PhotoImage->Offsets.Z, PhotoImage->Offsets.W);
	Ev.Status = CaptureStatus;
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

	PhotoPieces = Ev.Pieces;
	CapturedTexture = Ev.Texture;
	CaptureStatus = Ev.Status;
	bPhotoHeld = Ev.bHeld;
	bPhotoUsed = Ev.bUsed;
	bPhotoPreviewDirty = true;

	if (PhotoImage)
	{
		if (CapturedTexture)
		{
			PhotoImage->SetTexture(CapturedTexture.get());
			PhotoImage->Offsets.Z = Ev.ImageSize.X;
			PhotoImage->Offsets.W = Ev.ImageSize.Y;
		}
		else
		{
			PhotoImage->TexturePath = GetBridgePhoto().ImagePath;
			PhotoImage->OnLoaded();
			PhotoImage->Offsets.Z = 300.0f;
			PhotoImage->Offsets.W = 188.0f;
		}
	}
}

void APhotoPuzzlePlayerController::RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const bool bGrounded = Character.CharacterMovementComponent->IsMovingOnGround();
	if (RewindSamples.IsEmpty())
	{
		RewindSamples.Add({0.0f, Character.GetActorLocation(), ControlRotation, bGrounded});
		if (bGrounded) { LastGroundedTime = 0.0f; bHasGroundedSample = true; }
		return;
	}

	RecordTime += DeltaTime;
	SampleAccum += DeltaTime;
	if (bGrounded) { LastGroundedTime = RecordTime; bHasGroundedSample = true; }

	if (SampleAccum < RewindSampleInterval)
		return;
	SampleAccum = std::fmod(SampleAccum, RewindSampleInterval);
	RewindSamples.Add({RecordTime, Character.GetActorLocation(), ControlRotation, bGrounded});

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
		RewindSamples.Add({RecordTime, Character->GetActorLocation(), ControlRotation,
			Character->CharacterMovementComponent->IsMovingOnGround()});
	if (RewindSamples.Num() < 2)
		return false;

	if (bCapturePending)
	{
		if (PhotoModifier.IsValid())
			PhotoModifier->CancelCapture();
		bCapturePending = false;
	}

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
		RewindSamples.Add({RewindTime, Character->GetActorLocation(), ControlRotation, bGrounded});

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
		RecordRewindSample(*Character, DeltaTime);

	const bool bPreviewVisible = bPhotoHeld && Character;
	if (bPreviewVisible)
		UpdatePlacement(*Character);
	for (UStaticMeshComponent* Preview : PlacementPreviews)
		Preview->SetVisibility(bPreviewVisible);
	if (!PhotoHUD)
		return;

	PhotoFrame->Visibility = static_cast<int32>(bPhotoHeld ? EUIVisibility::Hidden : EUIVisibility::HitTestInvisible);
	PhotoImage->Visibility = static_cast<int32>(bPhotoHeld ? EUIVisibility::HitTestInvisible : EUIVisibility::Hidden);
	if (bCapturePending)
		PhotoPrompt->SetText("Taking photo...");
	else if (bPhotoUsed)
		PhotoPrompt->SetText("Cross to the exit     F  Take another photo     Hold R  Rewind");
	else if (bPhotoHeld && bCanPlace)
		PhotoPrompt->SetText("Left click  Place photo     E  Put photo away     Hold R  Rewind");
	else if (bPhotoHeld)
		PhotoPrompt->SetText("Cannot place this photo     E  Put photo away");
	else if (!CaptureStatus.empty())
		PhotoPrompt->SetText(CaptureStatus + "     F  Take photo     E  Hold photo     Hold R  Rewind");
	else
		PhotoPrompt->SetText("Turn around to see the photo platform     F  Take photo     E  Hold starter photo     Hold R  Rewind");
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
	if (!bPressed || !Character || GetWorld()->IsPaused() || bRewinding)
		return;

	if (Key == static_cast<int32>(EKeyCode::Space))
		Character->Jump();
	else if (Key == static_cast<int32>(EKeyCode::F) && !bPhotoHeld && !bCapturePending)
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
	else if (Key == static_cast<int32>(EKeyCode::E) && !bPhotoUsed && !bCapturePending)
	{
		bPhotoHeld = !bPhotoHeld;
		if (bPhotoHeld && bPhotoPreviewDirty)
		{
			RebuildPreviews();
			bPhotoPreviewDirty = false;
		}
	}
	else if (Key == static_cast<int32>(EKeyCode::LButton) && bPhotoHeld)
	{
		UpdatePlacement(*Character);
		if (bCanPlace)
			PlacePhoto();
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

	// 원본의 Mobility와 물리 바디 설정(시뮬레이션·중력·감쇠·질량·충돌 등)을 그대로 이어받는다.
	// 값만 바꾼 뒤 바디를 다시 만들어 반영한다
	if (Piece.BodySettings)
	{
		Box->GetBodyInstance().CopyBodyInstancePropertiesFrom(*Piece.BodySettings);
		Box->SetMobility(Piece.Mobility);
		Box->RecreatePhysicsState();
	}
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
