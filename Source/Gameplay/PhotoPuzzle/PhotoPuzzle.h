#pragma once

#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "Physics/BodyInstance.h"
#include "Math/Frustum.h"
#include "Render/StaticMeshData.h"
#include "UI/Image.h"
#include "UObject/WeakObjectPtr.h"

#include <memory>

#include "PhotoPuzzle.generated.h"

class UBoxComponent;
class UCameraModifier_Photo;
class UPrimitiveComponent;
class UMaterial;
class UStaticMesh;
class UStaticMeshComponent;
class UTextBlock;
class UTexture2D;
class UUserWidget;
class APhotoPuzzlePlatform;
struct FLuaScriptInstance;
struct FPhotoFrame;
struct FSceneView;
struct FMeshCutSolid;

struct FPhotoPuzzlePiece
{
	UStaticMesh* Mesh = nullptr;
	TArray<UMaterial*> Materials;
	FTransform BoxInPhoto;
	FTransform MeshInBox;
	FVector BoxExtent = FVector(50.0f, 50.0f, 50.0f);
	FStaticMeshData CapturedMesh;
	std::shared_ptr<const FMeshCutSolid> CapturedSolid;
	std::shared_ptr<const FBodyInstance> PhysicsSettings;
	EComponentMobility Mobility = EComponentMobility::Static;
	FMatrix CapturedMeshInPhoto;
	int32 CutMaterialSlot = INDEX_NONE;
	// Preserve the source marker for Lua when the piece is placed.
	bool bPhotoCaptureTarget = true;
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
	TArray<TWeakObjectPtr<AActor>> Overwritten;   // 이 배치로 덮어써 숨긴 액터. 되감기 때 되살린다
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
	TArray<FPhotoPuzzlePiece> Pieces;
	FFrustumPlanes Volume{};
	FMatrix PhotoToClip;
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
	UPhotoPuzzleFrame();
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	float FilmAspect;
};

UCLASS()
class UPhotoPuzzleImage : public UImage
{
	GENERATED_BODY()

public:
	void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	void SetMeshOverlay(const TArray<FPhotoPuzzlePiece>& Pieces, const FMatrix& PhotoToClip);
	void ToggleMeshOverlay() { bShowMeshOverlay = !bShowMeshOverlay; }

private:
	struct FOverlayTriangle
	{
		FVector2 Points[3];
		bool bCut;
	};
	TArray<FOverlayTriangle> OverlayTriangles;
	bool bShowMeshOverlay = false;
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
	~APhotoPuzzlePlayerController() override;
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
	void FinishPhotoCapture();
	void RebuildPreviews();
	void UpdatePlacement(APhotoPuzzleCharacter& Character);
	void PlacePhoto();
	bool FindCutTargets(TArray<APhotoPuzzlePlatform*>& OutTargets) const;
	void ClearPreviews();

	struct FPendingCapture;
	TUniquePtr<FPendingCapture> PendingCapture;
	TUniquePtr<FLuaScriptInstance> PhotoPolicy;
	FFrustumPlanes VolumeInPhoto{};
	FMatrix PhotoToClip;
	FFrustumPlanes PlacementVolume{};
	TArray<TUniquePtr<UStaticMesh>> PreviewMeshes;
	void RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime);
	void DiscardPhotoEvents(int32 Count);
	void PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned, TArray<TWeakObjectPtr<AActor>> Overwritten = {},
		TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets = {});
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
	UPhotoPuzzleImage* PhotoImage = nullptr;
	UTextBlock* PhotoPrompt = nullptr;
	TSharedPtr<UTexture2D> CapturedTexture;
	FString CaptureStatus;
	FString PlacementStatus;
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

	UPROPERTY(EditAnywhere)
	float CaptureMaxDepth = 2000.0f;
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
	~APhotoPuzzlePlatform() override;
	void BeginPlay() override;
	void EndPlay() override;
	void ApplyPhotoPiece(const FPhotoPuzzlePiece& Piece);
	UBoxComponent& GetBox() { return *Box; }
	const UBoxComponent& GetBox() const { return *Box; }
	const UStaticMeshComponent& GetMesh() const;
	UStaticMeshComponent* StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform,
		const FBodyInstance* Settings, const FMeshCutSolid* MovableSolid);
	void CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
		std::shared_ptr<const FMeshCutSolid> Solid, bool bCut, bool bUseBoxPhysics);
	void UndoPhotoCut();
	void DiscardOldestPhotoCut();
	bool IntersectsPhotoVolume(const FFrustumPlanes& WorldVolume) const;
	bool HasDebugPhotoCut() const { return DebugSourceMesh != nullptr; }
	const FMeshCutSolid* GetPhotoCutSolid() const { return PhotoCutSolid.get(); }
	bool IsPlacedPhotoPiece() const { return bPlacedPhotoPiece; }
	void SetPhotoPieceCaptureMetadata(const FPhotoPuzzlePiece& Piece)
	{
		bPlacedPhotoPiece = true;
		bPhotoCaptureTarget = Piece.bPhotoCaptureTarget;
	}

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = false;

private:
	UPROPERTY(EditAnywhere)
	FVector DebugCutHalfExtent = FVector(0, 0, 0);

	UPROPERTY(EditAnywhere)
	bool bDebugShowCavity = false;

	UStaticMesh* DebugSourceMesh = nullptr;
	FBodyInstance DebugSourceBoxSettings;
	bool bDebugBoxUsedDefaultCollision = false;
	EComponentMobility DebugSourceMeshMobility = EComponentMobility::Movable;
	TUniquePtr<UMaterial> DebugShellMaterial;
	TUniquePtr<UMaterial> DebugCutMaterial;
	TUniquePtr<UStaticMesh> DebugResultMesh;

	struct FPhotoCutState
	{
		std::shared_ptr<const FMeshCutSolid> PreviousSolid;
		TUniquePtr<UStaticMesh> PreviousMesh;
		UStaticMeshComponent* PreviousComponent = nullptr;
		FBodyInstance SourceCollision;
		FBodyInstance BoxCollision;
		bool bSourceUsedDefaultCollision = false;
		bool bBoxUsedDefaultCollision = false;
		bool bSourceVisible = false;
	};
	TArray<TUniquePtr<FPhotoCutState>> PhotoCutHistory;
	std::shared_ptr<const FMeshCutSolid> PhotoCutSolid;
	TUniquePtr<UStaticMesh> PhotoResultMesh;
	UStaticMeshComponent* PhotoResultComponent = nullptr;
	bool bPlacedPhotoPiece = false;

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
