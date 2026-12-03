#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "Render/Material.h"
#include "UI/TextBlock.h"
#include "UI/UserWidget.h"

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
}

void APhotoPuzzlePlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	const bool bJumpPressed = Key == static_cast<int32>(EKeyCode::Space) && bDown && !IsKeyDown(Key);
	Super::InputKey(Key, bDown, ViewportPosition);
	if (bJumpPressed)
	{
		if (auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn()))
			Character->Jump();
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

	auto* Mesh = CreateDefaultSubobject<UStaticMeshComponent>("PlatformMesh");
	Mesh->SetupAttachment(Box);
	Mesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	Mesh->SetCollisionProfileName(FName("NoCollision"));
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
