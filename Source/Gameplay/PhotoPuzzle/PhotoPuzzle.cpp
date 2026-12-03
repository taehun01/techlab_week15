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

namespace
{
constexpr float PlacementGrid = 50.0f;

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
	if (GetActorLocation().Z < StartLocation.Z - 1000.0f)
	{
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
	if (PhotoModifier.IsValid())
		PhotoModifier->CancelCapture();
	if (PhotoHUD)
		PhotoHUD->Destroy();
	delete CapturedTexture;
	CapturedTexture = nullptr;
	Super::EndPlay();
}

void APhotoPuzzlePlayerController::OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame)
{
	bCapturePending = false;
	TUniquePtr<UTexture2D> NewTexture(Texture);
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

	if (PhotoImage)
	{
		PhotoImage->SetTexture(NewTexture.get());
		PhotoImage->Offsets.Z = 300.0f * std::min(1.0f, static_cast<float>(Frame.Width) / Frame.Height);
		PhotoImage->Offsets.W = PhotoImage->Offsets.Z * Frame.Height / Frame.Width;
	}
	delete CapturedTexture;
	CapturedTexture = NewTexture.release();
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
	bCanPlace = !PhotoPieces.IsEmpty();
	bPlacementProtected = false;
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FPhotoPuzzlePiece& Piece = PhotoPieces[Index];
		const FTransform Box = PlaceBox(Piece.BoxInPhoto, Anchor);
		PlacementPreviews[Index]->GetAttachParent()->SetTransform(Box);

		const FCollisionShape Shape = FCollisionShape::MakeBox(Piece.BoxExtent * Box.Scale.GetAbs());
		TArray<FOverlapResult> Overlaps;
		if (!Piece.Mesh || GetWorld()->OverlapMultiByChannel(Overlaps, Box.Location, Box.Rotation,
			ECC_WorldStatic, Shape, FCollisionQueryParams()))
			bCanPlace = false;

		// 파괴 면역(#5) 오브젝트와 겹치면 지울 수 없으므로 배치를 막는다.
		// 충돌 채널에 안 잡히는 트리거(출구 등)도 막기 위해 경계로 따로 확인한다
		if (PhotoProtection::FindOverwriteBlocker(*GetWorld(), Box, Piece.BoxExtent))
		{
			bCanPlace = false;
			bPlacementProtected = true;
		}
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
	TArray<APhotoPuzzlePlatform*> Placed;
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
		auto* Platform = GetWorld()->SpawnActor<APhotoPuzzlePlatform>(NAME_None, &Box);
		if (!Platform)
		{
			for (APhotoPuzzlePlatform* Partial : Placed)
				GetWorld()->DestroyActor(Partial);
			return;
		}
		Platform->ApplyPhotoPiece(PhotoPieces[Index]);
		Placed.Add(Platform);
	}
	bPhotoUsed = true;
	bPhotoHeld = false;
	KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces", Placed.Num());
}

void APhotoPuzzlePlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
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
		PhotoPrompt->SetText("Cross to the exit     F  Take another photo");
	else if (bPhotoHeld && bCanPlace)
		PhotoPrompt->SetText("Left click  Place photo     E  Put photo away");
	else if (bPhotoHeld && bPlacementProtected)
		PhotoPrompt->SetText("Protected object in the way     E  Put photo away");
	else if (bPhotoHeld)
		PhotoPrompt->SetText("Placement blocked     Move and aim to clear the preview     E  Put photo away");
	else if (!CaptureStatus.empty())
		PhotoPrompt->SetText(CaptureStatus + "     F  Take photo     E  Hold photo");
	else
		PhotoPrompt->SetText("Turn around to see the photo platform     F  Take photo     E  Hold starter photo");
}

void APhotoPuzzlePlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	const bool bPressed = bDown && !IsKeyDown(Key);
	Super::InputKey(Key, bDown, ViewportPosition);
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bPressed || !Character || GetWorld()->IsPaused())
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
