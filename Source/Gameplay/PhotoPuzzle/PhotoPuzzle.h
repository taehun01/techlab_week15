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
	// 놓아서 생긴 발판이 다시 찍힐 수 있는지. 찍은 원본 발판의 bPhotoCaptureTarget을 이어받는다
	bool bPhotoCaptureTarget = true;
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
	bool bPlacementProtected = false;   // 파괴 면역 오브젝트(#5)와 겹쳐 배치가 막혔는지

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
