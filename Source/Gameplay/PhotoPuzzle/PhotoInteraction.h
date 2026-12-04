#pragma once

#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"
#include "Math/Transform.h"
#include "PhotoInteraction.generated.h"

class UBoxComponent;
class UMaterial;
class UPrimitiveComponent;
class UStaticMeshComponent;
class UTexture2D;

UENUM()
enum class EInteractableKind : uint8
{
	Generic,
	Holdable,
	PhotoPickup
};

// 오브젝트 상호작용 컴포넌트 (#10)
//   액터에 붙이면 1인칭 시선 레이캐스트로 감지되어 하이라이트되고 [E] 키로 집기·들고 이동·놓기가 가능하다.
UCLASS()
class UInteractableComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	void BeginPlay() override;
	void EndPlay() override;

	UPROPERTY(EditAnywhere)
	EInteractableKind Kind = EInteractableKind::Holdable;

	UPROPERTY(EditAnywhere)
	FString DisplayName = "Object";

	UPROPERTY(EditAnywhere)
	FString ActionLabel = "Pick up";

	UPROPERTY(EditAnywhere)
	bool bInteractable = true;

	// 시선 레이캐스트 상호작용 가능 거리 (cm)
	UPROPERTY(EditAnywhere)
	float MaxInteractDistance = 300.0f;

	// 들고 있을 때 카메라 기준 로컬 오프셋 (X: 앞, Y: 오른쪽, Z: 위, cm)
	UPROPERTY(EditAnywhere)
	FVector HoldOffset = FVector(68.0f, 24.0f, -18.0f);

	// 들고 있을 때 카메라 시야에 추가로 더할 회전 (도)
	UPROPERTY(EditAnywhere)
	FRotator HoldRotation = FRotator(0.0f, 0.0f, 0.0f);

	// 상호작용 가능 하이라이트 강조 색
	UPROPERTY(EditAnywhere, Type = LinearColor)
	FVector4 HighlightColor = FVector4(1.0f, 0.92f, 0.55f, 1.0f);

	void SetHighlighted(bool bInHighlighted);
	bool IsHighlighted() const { return bHighlighted; }

	// 집기/놓기 및 되감기 시 물리 시뮬레이션과 충돌을 일시 중지·복원한다
	void BeginHold();
	void EndHold(const FTransform& DropTransform);
	void SetRewindSuspended(bool bSuspended);
	void SyncHeldStateFromRewind(bool bInHeld);
	bool IsHeld() const { return bHeld; }

	FString GetInteractPrompt() const;

private:
	struct FMaterialSlotBackup
	{
		UStaticMeshComponent* Mesh = nullptr;
		int32 Slot = 0;
		UMaterial* OriginalMaterial = nullptr;
		UMaterial* HighlightMaterial = nullptr;
	};

	struct FCollisionBackup
	{
		UPrimitiveComponent* Primitive = nullptr;
		ECollisionEnabled CollisionEnabled = ECollisionEnabled::QueryAndPhysics;
		bool bSimulatePhysics = false;
	};

	void BuildHighlightCache();
	void ClearHighlight();
	void EnsureDefaultCollisionCache();
	void SetPhysicsSuspended(bool bSuspended);

	TArray<FMaterialSlotBackup> HighlightSlots;
	TArray<FCollisionBackup> DefaultCollisions;
	bool bDefaultCollisionCached = false;
	bool bPhysicsSuspended = false;
	bool bHighlighted = false;
	bool bHeld = false;
};

// 네모 배터리 액터 (#10)
//   물리 시뮬레이션이 켜진 정육면체 배터리. 시선으로 조준해 [E]로 집어 들고 이동·놓기가 가능하다.
UCLASS()
class APhotoPuzzleBattery : public AActor
{
	GENERATED_BODY()

public:
	APhotoPuzzleBattery();

	UBoxComponent* GetBox() const { return Box; }
	UInteractableComponent* GetInteractable() const { return Interactable; }

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = true;

private:
	UBoxComponent* Box = nullptr;
	UStaticMeshComponent* BodyMesh = nullptr;
	UStaticMeshComponent* AccentBandMesh = nullptr;
	UStaticMeshComponent* TerminalMesh = nullptr;
	UStaticMeshComponent* TerminalMesh2 = nullptr;
	UInteractableComponent* Interactable = nullptr;
};

struct FPreCapturedPhoto;

// 월드에 놓인 픽업 사진 액터 (#10)
//   바닥·탁자 위에 놓인 폴라로이드 사진. [E]로 주우면 플레이어가 3D 사진 카드로 손에 들게 된다.
UCLASS()
class APhotoPickupActor : public AActor
{
	GENERATED_BODY()

public:
	APhotoPickupActor();
	~APhotoPickupActor() override;
	void BeginPlay() override;
	void EndPlay() override;

	UPROPERTY(EditAnywhere)
	FString PhotoTitle = "Bridge Photo";

	UPROPERTY(EditAnywhere)
	FString ImagePath = "Content/PhotoPuzzle/BridgePhoto.png";

	// true면 PhotoPreset에 정의된 미리 준비된 3D 사진 조각 데이터를 지급한다
	UPROPERTY(EditAnywhere)
	bool bUseStarterBridgePhoto = true;

	// 미리 준비된 사진 프리셋 이름 ("Bridge", "AharonStairRoom", "AharonArchPassage")
	UPROPERTY(EditAnywhere)
	FString PhotoPreset = "Bridge";

	// true면 BeginPlay 후 씬 내 CaptureLocation/CaptureRotation에서 오프스크린 카메라로 실제 3D 장면을 찍어
	// 사진 텍스처와 프러스텀 클리핑 조각을 자동 생성한다 (실제 게임 내 촬영과 1:1 원근 일치)
	UPROPERTY(EditAnywhere)
	bool bCaptureFromScene = false;

	UPROPERTY(EditAnywhere)
	FVector CaptureLocation = FVector(0.0f, 0.0f, 0.0f);

	UPROPERTY(EditAnywhere)
	FRotator CaptureRotation = FRotator(0.0f, 0.0f, 0.0f);

	UPROPERTY(EditAnywhere, meta = (ClampMin = 20, ClampMax = 120, Delta = 1))
	float CaptureFOV = 60.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 200, ClampMax = 10000, Delta = 50))
	float CaptureMaxDepth = 2000.0f;

	bool CaptureFromWorld();
	void TickPendingCapture();
	bool HasCapturedPhotoData() const { return PreCaptured != nullptr; }
	const FPreCapturedPhoto* GetPreCapturedPhoto() const { return PreCaptured.get(); }

	void SetPickedUp(bool bInPickedUp);
	bool IsPickedUp() const { return bPickedUp; }
	UTexture2D* GetPhotoTexture() const;
	UInteractableComponent* GetInteractable() const { return Interactable; }

private:
	void ResetPreCapturedPhoto();
	void RefreshPhotoVisual();

	UBoxComponent* Box = nullptr;
	UStaticMeshComponent* FrameMesh = nullptr;
	UStaticMeshComponent* PictureMesh = nullptr;
	UInteractableComponent* Interactable = nullptr;
	UMaterial* PictureMaterial = nullptr;
	UTexture2D* LoadedTexture = nullptr;
	TSharedPtr<UTexture2D> CapturedSceneTexture;
	TSharedPtr<FPreCapturedPhoto> PreCaptured;
	int32 PendingCaptureFrames = 0;
	bool bPickedUp = false;
};

namespace PhotoInteraction
{
	UInteractableComponent* Find(AActor* Actor);
	const UInteractableComponent* Find(const AActor* Actor);
	bool CanInteract(const AActor* Actor);
}
