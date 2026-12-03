#pragma once

#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "UI/Widget.h"
#include "UObject/WeakObjectPtr.h"
#include "PhotoPuzzle.generated.h"

class UBoxComponent;
class UCameraModifier_Photo;
class UPrimitiveComponent;
class UImage;
class UMaterial;
class UStaticMesh;
class UStaticMeshComponent;
class UTextBlock;
class UTexture2D;
class UUserWidget;
struct FPhotoFrame;
struct FSceneView;

struct FPhotoPuzzlePiece
{
	UStaticMesh* Mesh = nullptr;
	TArray<UMaterial*> Materials;
	FTransform BoxInPhoto;
	FTransform MeshInBox;
	FVector BoxExtent = FVector(50.0f, 50.0f, 50.0f);
};

struct FRewindSample
{
	float Time = 0.0f;
	FVector Location;
	FRotator ControlRotation;
	bool bGrounded = false;
};

struct FRewindPhotoEvent
{
	float Time = 0.0f;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	TArray<FPhotoPuzzlePiece> Pieces;
	TSharedPtr<UTexture2D> Texture;
	FVector2 ImageSize = FVector2(300.0f, 188.0f);
	FString Status;
	bool bHeld = false;
	bool bUsed = false;
};

UCLASS()
class UPhotoPuzzleFrame : public UWidget
{
	GENERATED_BODY()

public:
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
};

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
	void ResetFrameInput() override;
	bool IsRewinding() const { return bRewinding; }
	bool StartAutoRewind();
	void SetRewindEnabled(bool bInEnabled);

private:
	void OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame);
	void RebuildPreviews();
	void UpdatePlacement(APhotoPuzzleCharacter& Character);
	void PlacePhoto();
	void RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime);
	void PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned);
	bool StartRewind(bool bAuto, float TargetTime);
	void TickRewind(APhotoPuzzleCharacter& Character, float DeltaTime);
	void StopRewind();
	void ApplyPhotoEvent(const FRewindPhotoEvent& Event);

	TWeakObjectPtr<UCameraModifier_Photo> PhotoModifier;
	TArray<FPhotoPuzzlePiece> PhotoPieces;
	TArray<UStaticMeshComponent*> PlacementPreviews;
	TArray<FRewindSample> RewindSamples;
	TArray<FRewindPhotoEvent> RewindEvents;
	UMaterial* ValidPreviewMaterial = nullptr;
	UMaterial* BlockedPreviewMaterial = nullptr;
	UUserWidget* PhotoHUD = nullptr;
	UPhotoPuzzleFrame* PhotoFrame = nullptr;
	UImage* PhotoImage = nullptr;
	UTextBlock* PhotoPrompt = nullptr;
	TSharedPtr<UTexture2D> CapturedTexture;
	FString CaptureStatus;
	float RecordTime = 0.0f;
	float SampleAccum = 0.0f;
	float LastGroundedTime = 0.0f;
	float RewindTime = 0.0f;
	float RewindTargetTime = 0.0f;
	float RewindHoldTime = 0.0f;
	bool bCapturePending = false;
	bool bPhotoPreviewDirty = false;
	bool bPhotoHeld = false;
	bool bPhotoUsed = false;
	bool bCanPlace = false;
	bool bRewindEnabled = true;
	bool bRewinding = false;
	bool bAutoRewind = false;
	bool bHasGroundedSample = false;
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
	void ApplyPhotoPiece(const FPhotoPuzzlePiece& Piece);
	const UBoxComponent& GetBox() const { return *Box; }
	const UStaticMeshComponent& GetMesh() const { return *Mesh; }

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = false;

private:
	UBoxComponent* Box = nullptr;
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
