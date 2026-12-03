#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "Render/Material.h"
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

FTransform GetPhotoAnchor(const FVector& Eye, float Yaw)
{
	const FQuat Rotation = FRotator(0, Snap(Yaw, 15.0f), 0).Quaternion();
	const FVector Origin = Eye + FRotator(0, Yaw, 0).Quaternion().GetForwardVector() * 575.0f;
	return FTransform(Rotation, FVector(Snap(Origin.X, PlacementGrid), Snap(Origin.Y, PlacementGrid),
		0.0f));
}

FTransform PlaceBox(const FTransform& Piece, const FTransform& Anchor)
{
	return FTransform(Anchor.Rotation * Piece.Rotation,
		Anchor.Location + Anchor.Rotation.RotateVector(Piece.Location), Piece.Scale);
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
	PlacementPreview = CreateDefaultSubobject<UStaticMeshComponent>("PhotoPlacementPreview");
	SetRootComponent(PlacementPreview);
	PlacementPreview->SetVisibility(false);
	PlacementPreview->SetCollisionProfileName(FName("NoCollision"));
	PlacementPreview->bCastShadow = false;
	PlacementPreview->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>(GetBridgePhoto().MeshPath));
}

void APhotoPuzzlePlayerController::BeginPlay()
{
	Super::BeginPlay();
	ValidPreviewMaterial = MakePhotoMaterial(FVector4(0.04f, 0.9f, 0.7f, 0.57f), EMaterialBlendMode::Translucent);
	BlockedPreviewMaterial = MakePhotoMaterial(FVector4(1.0f, 0.12f, 0.08f, 0.57f), EMaterialBlendMode::Translucent);
	PlacedMaterial = MakePhotoMaterial(FVector4(0.12f, 0.55f, 0.5f, 1), EMaterialBlendMode::Opaque);

	PhotoHUD = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(PhotoHUD);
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
		PhotoImage = nullptr;
		PhotoPrompt = nullptr;
	};
	PhotoHUD->AddToViewport();
	if (!PhotoHUD->IsInViewport())
		PhotoHUD->Destroy();
}

void APhotoPuzzlePlayerController::EndPlay()
{
	if (PhotoHUD)
		PhotoHUD->Destroy();
	Super::EndPlay();
}

bool APhotoPuzzlePlayerController::CanPlacePhoto() const
{
	const FCollisionShape Shape = FCollisionShape::MakeBox(PreviewTransform.Scale.GetAbs() * 50.0f);
	TArray<FOverlapResult> Overlaps;
	return !GetWorld()->OverlapMultiByChannel(Overlaps, PreviewTransform.Location, PreviewTransform.Rotation,
		ECC_WorldStatic, Shape, FCollisionQueryParams());
}

void APhotoPuzzlePlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	bPreviewVisible = bPhotoHeld && Character && PlacementPreview->GetStaticMesh();
	bool bCanPlace = false;
	if (bPreviewVisible)
	{
		FMinimalViewInfo View;
		Character->CalcCamera(0.0f, View);
		PreviewTransform = PlaceBox(GetBridgePhoto().PlatformInPhoto, GetPhotoAnchor(View.Location, View.Rotation.Yaw));
		bCanPlace = CanPlacePhoto();
		PlacementPreview->SetTransform(PreviewTransform);
		UMaterial* Material = bCanPlace ? ValidPreviewMaterial : BlockedPreviewMaterial;
		if (PlacementPreview->GetMaterial(0) != Material)
			PlacementPreview->SetMaterial(0, Material);
	}
	PlacementPreview->SetVisibility(bPreviewVisible);
	if (!PhotoHUD)
		return;

	PhotoImage->Visibility = static_cast<int32>(bPhotoHeld ? EUIVisibility::HitTestInvisible : EUIVisibility::Hidden);
	if (bPhotoUsed)
		PhotoPrompt->SetText("Cross the bridge to the exit");
	else if (!bPhotoHeld)
		PhotoPrompt->SetText("E  Hold bridge photo");
	else if (bCanPlace)
		PhotoPrompt->SetText("Left click  Place bridge     E  Put photo away");
	else
		PhotoPrompt->SetText("Placement blocked    Aim straight across the gap and move toward the edge");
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
	else if (Key == static_cast<int32>(EKeyCode::E) && !bPhotoUsed)
	{
		bPhotoHeld = !bPhotoHeld;
		bPreviewVisible = false;
	}
	else if (Key == static_cast<int32>(EKeyCode::LButton) && bPhotoHeld && bPreviewVisible && CanPlacePhoto())
	{
		if (auto* Platform = GetWorld()->SpawnActor<APhotoPuzzlePlatform>(NAME_None, &PreviewTransform))
		{
			Platform->SetPlatformMesh(PlacementPreview->GetStaticMesh(), PlacedMaterial);
			bPhotoUsed = true;
			bPhotoHeld = false;
			KRS_LOG(Info, "[PhotoPuzzle] Bridge placed");
		}
	}
}

APhotoPuzzleGameMode::APhotoPuzzleGameMode()
{
	DefaultPawnClass = APhotoPuzzleCharacter::StaticClass();
	PlayerControllerClass = APhotoPuzzlePlayerController::StaticClass();
}

APhotoPuzzlePlatform::APhotoPuzzlePlatform()
{
	auto* Box = CreateDefaultSubobject<UBoxComponent>("PlatformBox");
	SetRootComponent(Box);
	Box->SetMobility(EComponentMobility::Static);
	Box->SetCollisionProfileName(FName("BlockAll"));
	Box->bGenerateOverlapEvents = false;

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>("PlatformMesh");
	Mesh->SetupAttachment(Box);
	Mesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	Mesh->SetCollisionProfileName(FName("NoCollision"));
}

void APhotoPuzzlePlatform::SetPlatformMesh(UStaticMesh* InMesh, UMaterial* InMaterial)
{
	Mesh->SetStaticMesh(InMesh);
	Mesh->SetMaterial(0, InMaterial);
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
