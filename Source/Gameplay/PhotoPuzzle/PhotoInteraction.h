#pragma once

#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"
#include "Math/Transform.h"
#include "PhotoInteraction.generated.h"

class UBoxComponent;
class UMaterial;
class UParticleSystemComponent;
class UPhotoCuttableComponent;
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
	FString DisplayName = "물건";

	UPROPERTY(EditAnywhere)
	FString ActionLabel = "줍기";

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
	FString GetPromptDisplayName() const;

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
	void BeginPlay() override;

	UBoxComponent* GetBox() const { return Box; }
	UInteractableComponent* GetInteractable() const { return Interactable; }
	UPhotoCuttableComponent* GetCuttable() const { return Cuttable; }
	void SetGrayscale();
	bool IsGrayscale() const { return bGrayscale; }
	bool IsDamaged() const { return bDamaged; }
	bool IsCompletelyRemoved() const { return bCompletelyRemoved; }
	bool CanProvidePower() const { return !bDamaged && !bCompletelyRemoved; }

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = true;

private:
	void OnCutStateChanged(bool bInCut, bool bInCompletelyRemoved);

	UBoxComponent* Box = nullptr;
	UStaticMeshComponent* BodyMesh = nullptr;
	UStaticMeshComponent* AccentBandMesh = nullptr;
	UStaticMeshComponent* TerminalMesh = nullptr;
	UStaticMeshComponent* TerminalMesh2 = nullptr;
	UInteractableComponent* Interactable = nullptr;
	UPhotoCuttableComponent* Cuttable = nullptr;
	UParticleSystemComponent* DamagedParticles = nullptr;
	bool bGrayscale = false;
	bool bDamaged = false;
	bool bCompletelyRemoved = false;
};

struct FPreCapturedPhoto;

// 월드에 놓인 픽업 사진 액터 (#10, #52)
//   바닥·탁자 위에 놓인 폴라로이드 사진. [E]로 주우면 연결된 .kphoto 사진 에셋이나 씬 캡처 결과를 손에 들게 된다.
UCLASS()
class APhotoPickupActor : public AActor
{
	GENERATED_BODY()

public:
	APhotoPickupActor();
	~APhotoPickupActor() override;

	void PostConstruct() override;
	void PostDuplicate(bool bDuplicateForPIE) override;
	void PostEditChangeProperty(const FProperty& Property) override;
	void RegisterAllComponents() override;
	using Super::Serialize;
	void Serialize(FStructuredArchive::FRecord Record) override;
	void BeginPlay() override;
	void EndPlay() override;

	UPROPERTY(EditAnywhere)
	FString PhotoTitle = "Photo";

	UPROPERTY(EditAnywhere)
	FString PhotoAssetPath;

	// true면 BeginPlay 후 씬 내 CaptureLocation/CaptureRotation에서 오프스크린 카메라로 실제 3D 장면을 찍어
	// 사진 텍스처와 프러스텀 클리핑 조각을 자동 생성한다 (실제 게임 내 촬영과 1:1 원근 일치)
	UPROPERTY(EditAnywhere)
	bool bCaptureFromScene = false;

	UPROPERTY(EditAnywhere)
	bool bCaptureGrayscale = false;

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = false;

	// A captured copy of this pickup gives the player the photo that contains it.
	UPROPERTY(EditAnywhere)
	bool bRepeatContainingPhoto = false;

	UPROPERTY(EditAnywhere)
	bool bRequireUprightPlacement = false;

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
	const TSharedPtr<const FPreCapturedPhoto>& GetPreCapturedPhoto() const { return PreCaptured; }
	void SetPreCapturedPhoto(TSharedPtr<const FPreCapturedPhoto> Data);

	void SetPhotoAssetPath(const FString& InPath);
	void RefreshPhotoVisual();
	void SetPickedUp(bool bInPickedUp);
	bool IsPickedUp() const { return bPickedUp; }
	UTexture2D* GetPhotoTexture() const;
	float GetPhotoAspect() const { return PhotoAspect; }
	const FString& GetResolvedThumbnailPath() const { return ResolvedThumbnailPath; }
	UInteractableComponent* GetInteractable() const { return Interactable; }
	// 사진 썸네일 표면 메시를 반환해 스타일 오버라이드에서 보호할 수 있게 한다.
	const UStaticMeshComponent* GetPictureMesh() const { return PictureMesh; }

private:
	void ResetPreCapturedPhoto();
	UBoxComponent* Box = nullptr;
	UStaticMeshComponent* FrameMesh = nullptr;
	UStaticMeshComponent* PictureMesh = nullptr;
	UInteractableComponent* Interactable = nullptr;
	UMaterial* PictureMaterial = nullptr;
	UTexture2D* LoadedTexture = nullptr;
	FString ResolvedThumbnailPath;
	float PhotoAspect = 1.5f;
	bool bVisualDirty = true;
	TSharedPtr<UTexture2D> CapturedSceneTexture;
	TSharedPtr<const FPreCapturedPhoto> PreCaptured;
	int32 PendingCaptureFrames = 0;
	bool bCapturingFromScene = false;
	bool bPickedUp = false;
};

namespace PhotoInteraction
{
	UInteractableComponent* Find(AActor* Actor);
	const UInteractableComponent* Find(const AActor* Actor);
	bool CanInteract(const AActor* Actor);
}
