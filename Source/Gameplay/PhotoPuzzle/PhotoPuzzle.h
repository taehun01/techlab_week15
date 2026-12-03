#pragma once

#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "PhotoPuzzle.generated.h"

class UPrimitiveComponent;
class UImage;
class UMaterial;
class UStaticMesh;
class UStaticMeshComponent;
class UTextBlock;
class UUserWidget;

UCLASS()
class APhotoPuzzleCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	APhotoPuzzleCharacter();
	void BeginPlay() override;
	void Tick(float DeltaTime) override;
	void AddControllerPitchInput(float Value) override {}

private:
	FVector StartLocation;
};

UCLASS()
class APhotoPuzzlePlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	APhotoPuzzlePlayerController();
	void BeginPlay() override;
	void EndPlay() override;
	void Tick(float DeltaTime) override;
	void InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition) override;

private:
	bool CanPlacePhoto() const;

	UStaticMeshComponent* PlacementPreview = nullptr;
	UMaterial* ValidPreviewMaterial = nullptr;
	UMaterial* BlockedPreviewMaterial = nullptr;
	UMaterial* PlacedMaterial = nullptr;
	UUserWidget* PhotoHUD = nullptr;
	UImage* PhotoImage = nullptr;
	UTextBlock* PhotoPrompt = nullptr;
	FTransform PreviewTransform;
	bool bPhotoHeld = false;
	bool bPhotoUsed = false;
	bool bPreviewVisible = false;
};

UCLASS()
class APhotoPuzzleGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	APhotoPuzzleGameMode();
};

UCLASS()
class APhotoPuzzlePlatform : public AActor
{
	GENERATED_BODY()

public:
	APhotoPuzzlePlatform();
	void SetPlatformMesh(UStaticMesh* InMesh, UMaterial* InMaterial);

private:
	UStaticMeshComponent* Mesh = nullptr;
};

UCLASS()
class APhotoPuzzleExit : public AActor
{
	GENERATED_BODY()

public:
	APhotoPuzzleExit();
	void BeginPlay() override;
	void EndPlay() override;

private:
	void HandleBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComponent);

	bool bReached = false;
};
