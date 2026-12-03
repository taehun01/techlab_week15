#pragma once

#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/PhotoCapture/CameraCapture.h"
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

	// 사진용 Frustum의 Near/Far (카메라 전방 기준 cm). 사진에 담길 깊이 범위다
	UPROPERTY(EditAnywhere)
	float PhotoNear = 30.0f;
	UPROPERTY(EditAnywhere)
	float PhotoFar = 3000.0f;
	// 마지막 촬영의 Frustum과 판정 결과를 디버그 선으로 계속 보여 준다
	UPROPERTY(EditAnywhere)
	bool bDrawCameraCaptureDebug = true;

	const FCameraCapture* GetLastCameraCapture() const { return bHasCameraCapture ? &LastCameraCapture : nullptr; }

private:
	void OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame);
	void RebuildPreviews();
	void UpdatePlacement(APhotoPuzzleCharacter& Character);
	void PlacePhoto();

	TWeakObjectPtr<UCameraModifier_Photo> PhotoModifier;
	TArray<FPhotoPuzzlePiece> PhotoPieces;
	TArray<UStaticMeshComponent*> PlacementPreviews;
	UMaterial* ValidPreviewMaterial = nullptr;
	UMaterial* BlockedPreviewMaterial = nullptr;
	UUserWidget* PhotoHUD = nullptr;
	UPhotoPuzzleFrame* PhotoFrame = nullptr;
	UImage* PhotoImage = nullptr;
	UTextBlock* PhotoPrompt = nullptr;
	UTexture2D* CapturedTexture = nullptr;
	FString CaptureStatus;
	bool bCapturePending = false;
	bool bPhotoPreviewDirty = false;
	bool bPhotoHeld = false;
	bool bPhotoUsed = false;
	bool bCanPlace = false;

	// (1) 단계 판정 결과. 아직 배치에는 쓰지 않고 디버그·로그로만 확인한다
	FCameraCapture LastCameraCapture;
	bool bHasCameraCapture = false;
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
