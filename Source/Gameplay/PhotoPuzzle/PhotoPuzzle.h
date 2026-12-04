#pragma once

#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "UI/Widget.h"
#include "UObject/WeakObjectPtr.h"
#include "PhotoPuzzle.generated.h"

class APhotoPickupActor;
class UBoxComponent;
class UCameraModifier_Photo;
class UInteractableComponent;
class UPrimitiveComponent;
class UImage;
class UMaterial;
class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UTextBlock;
class UTexture2D;
class UUserWidget;
struct FPhotoFrame;
struct FSceneView;

enum class EHeldObjectState : uint8
{
	None,
	Item,
	Photo
};

struct FPhotoPuzzlePiece
{
	UStaticMesh* Mesh = nullptr;
	TArray<UMaterial*> Materials;
	FTransform BoxInPhoto;
	FTransform MeshInBox;
	FVector BoxExtent = FVector(50.0f, 50.0f, 50.0f);
	// 놓아서 생긴 발판이 다시 찍힐 수 있는지. 찍은 원본 발판의 bPhotoCaptureTarget을 이어받는다
	bool bPhotoCaptureTarget = true;
};

struct FRewindInteractableState
{
	TWeakObjectPtr<AActor> Actor;
	FVector Location;
	FRotator Rotation;
	bool bHeld = false;
	bool bPickedUp = false;
};

struct FRewindSample
{
	float Time = 0.0f;
	FVector Location;
	FRotator ControlRotation;
	bool bGrounded = false;
	TArray<FRewindInteractableState> Interactables;
};

struct FRewindPhotoEvent
{
	float Time = 0.0f;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	TArray<TWeakObjectPtr<AActor>> Overwritten;   // 이 배치로 덮어써 숨긴 액터. 되감기 때 되살린다
	TWeakObjectPtr<APhotoPickupActor> PickedUpPhoto; // 월드에서 주운 사진 액터. 되감기 때 제자리에 되살린다
	TArray<FPhotoPuzzlePiece> Pieces;
	TSharedPtr<UTexture2D> Texture;
	FString StarterImagePath;
	FVector2 ImageSize = FVector2(300.0f, 188.0f);
	FString Status;
	bool bHasPhoto = false;
	bool bHeld = false;
	bool bUsed = false;
};

UCLASS()
class UPhotoPuzzleFrame : public UWidget
{
	GENERATED_BODY()

public:
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;

	bool bShowCaptureFrame = true;
	bool bShowCrosshair = true;
	bool bInteractFocused = false;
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
	EHeldObjectState GetHeldState() const { return HeldState; }
	AActor* GetHeldActor() const { return HeldActor.Get(); }

private:
	void OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame);
	void CreateHeldPhotoCard();
	void UpdateHeldPhotoVisual(UTexture2D* Texture, float Aspect);
	void UpdateHeldPhotoTransform(APhotoPuzzleCharacter& Character);
	void UpdateInteractionFocus(APhotoPuzzleCharacter& Character);
	void ClearInteractionFocus();
	void TryPickUp(APhotoPuzzleCharacter& Character, AActor& Target, UInteractableComponent& Interactable);
	void UpdateHeldItem(APhotoPuzzleCharacter& Character, float DeltaTime);
	void DropHeldItem(APhotoPuzzleCharacter& Character);
	void SetPhotoHeld(bool bInHeld);
	void GrantStarterBridgePhoto(const FString& ImagePath);
	void RebuildPreviews();
	void UpdatePlacement(APhotoPuzzleCharacter& Character);
	void PlacePhoto();
	void RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime);
	void CaptureInteractables(TArray<FRewindInteractableState>& OutStates) const;
	void SetAllInteractablesRewindSuspended(bool bSuspended);
	void PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned, TArray<TWeakObjectPtr<AActor>> Overwritten = {},
		APhotoPickupActor* PickedUpPhoto = nullptr);
	bool StartRewind(bool bAuto, float TargetTime);
	void TickRewind(APhotoPuzzleCharacter& Character, float DeltaTime);
	void StopRewind();
	void ApplyPhotoEvent(const FRewindPhotoEvent& Event);

	TWeakObjectPtr<UCameraModifier_Photo> PhotoModifier;
	TWeakObjectPtr<AActor> HeldActor;
	TWeakObjectPtr<UInteractableComponent> FocusedInteractable;
	TArray<FPhotoPuzzlePiece> PhotoPieces;
	TArray<UStaticMeshComponent*> PlacementPreviews;
	TArray<FRewindSample> RewindSamples;
	TArray<FRewindPhotoEvent> RewindEvents;
	USceneComponent* HeldPhotoRoot = nullptr;
	UStaticMeshComponent* HeldPhotoFrameMesh = nullptr;
	UStaticMeshComponent* HeldPhotoPictureMesh = nullptr;
	UMaterial* HeldPhotoPictureMaterial = nullptr;
	UMaterial* ValidPreviewMaterial = nullptr;
	UMaterial* BlockedPreviewMaterial = nullptr;
	UUserWidget* PhotoHUD = nullptr;
	UPhotoPuzzleFrame* PhotoFrame = nullptr;
	UImage* PhotoImage = nullptr;
	UTextBlock* PhotoPrompt = nullptr;
	TSharedPtr<UTexture2D> CapturedTexture;
	FString StarterPhotoImagePath;
	FString CaptureStatus;
	EHeldObjectState HeldState = EHeldObjectState::None;
	float HeldPhotoAspect = 300.0f / 188.0f;
	float RecordTime = 0.0f;
	float SampleAccum = 0.0f;
	float LastGroundedTime = 0.0f;
	float RewindTime = 0.0f;
	float RewindTargetTime = 0.0f;
	float RewindHoldTime = 0.0f;
	bool bCapturePending = false;
	bool bPhotoPreviewDirty = false;
	bool bHasPhoto = false;
	bool bPhotoHeld = false;
	bool bPhotoPlacementAiming = false;
	bool bPhotoUsed = false;
	bool bCanPlace = false;
	bool bSnapHeldItem = false;
	bool bRewindEnabled = true;
	bool bRewinding = false;
	bool bAutoRewind = false;
	bool bHasGroundedSample = false;

	// 찍은 사진 앵커의 pitch·yaw·roll을 이 각도(도) 단위로 끊는다. 0이면 보는 각도 그대로 놓는다 (기본).
	// 끊으면 경계 근처에서 같은 시점이어도 한 단계 어긋나고, 눈을 중심으로 회전해 먼 조각이 크게 튄다
	UPROPERTY(EditAnywhere)
	float PlacementAngleSnap = 0.0f;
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
