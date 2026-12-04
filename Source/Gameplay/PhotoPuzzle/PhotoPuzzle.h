#pragma once

#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "Physics/BodyInstance.h"
#include "Math/Frustum.h"
#include "Render/StaticMeshData.h"
#include "UI/Image.h"
#include "UObject/WeakObjectPtr.h"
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

struct FPhotoPuzzlePiece
{
	UStaticMesh* Mesh = nullptr;
	TArray<UMaterial*> Materials;
	FTransform BoxInPhoto;
	FTransform MeshInBox;
	FVector BoxExtent = FVector(50.0f, 50.0f, 50.0f);
	FStaticMeshData CapturedMesh;
	FMatrix CapturedMeshInPhoto;
	int32 CutMaterialSlot = INDEX_NONE;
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
	FFrustumPlanes PlacementVolume{};
	TArray<TUniquePtr<UStaticMesh>> PreviewMeshes;

	TWeakObjectPtr<UCameraModifier_Photo> PhotoModifier;
	TArray<FPhotoPuzzlePiece> PhotoPieces;
	TArray<UStaticMeshComponent*> PlacementPreviews;
	UMaterial* ValidPreviewMaterial = nullptr;
	UMaterial* BlockedPreviewMaterial = nullptr;
	UUserWidget* PhotoHUD = nullptr;
	UPhotoPuzzleFrame* PhotoFrame = nullptr;
	UPhotoPuzzleImage* PhotoImage = nullptr;
	UTextBlock* PhotoPrompt = nullptr;
	UTexture2D* CapturedTexture = nullptr;
	FString CaptureStatus;
	FString PlacementStatus;
	bool bCapturePending = false;
	bool bPhotoPreviewDirty = false;
	bool bPhotoHeld = false;
	bool bPhotoUsed = false;
	bool bCanPlace = false;

	UPROPERTY(EditAnywhere)
	float CaptureMaxDepth = 2000.0f;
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
	const UBoxComponent& GetBox() const { return *Box; }
	const UStaticMeshComponent& GetMesh() const;
	UStaticMeshComponent* StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform);
	void CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
		const FFrustumPlanes* CutPlanes = nullptr);
	bool IntersectsPhotoVolume(const FFrustumPlanes& WorldVolume) const;
	bool HasPhotoCut() const { return bPhotoCut || DebugSourceMesh != nullptr; }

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

	TUniquePtr<UStaticMesh> PhotoResultMesh;
	UStaticMeshComponent* PhotoResultComponent = nullptr;
	FFrustumPlanes PreviousCutPlanes{};
	bool bPhotoCut = false;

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
