#pragma once

#include "GameFramework/Actor.h"
#include "Math/Frustum.h"
#include "UObject/WeakObjectPtr.h"
#include "PerspectivePhoto.generated.h"

class UMaterial;
class UPrimitiveComponent;
class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UTexture2D;
struct FMinimalViewInfo;

USTRUCT()
struct FPerspectiveFragmentDesc
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, meta = (ClampMin = 0, ClampMax = 1, Delta = 0.01))
	float UMin = 0.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 0, ClampMax = 1, Delta = 0.01))
	float VMin = 0.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 0, ClampMax = 1, Delta = 0.01))
	float UMax = 1.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 0, ClampMax = 1, Delta = 0.01))
	float VMax = 1.0f;

	// 목표 시점(액터 루트)에서 이 조각까지의 거리 (cm)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 30, Delta = 5))
	float Depth = 300.0f;

	// 조각 하단에 바닥까지 뻗는 나무 지지대를 생성할지 여부
	UPROPERTY(EditAnywhere)
	bool bGeneratePost = true;
};

// 원근 정렬 착시 사진 퍼즐 액터
//   루트 Transform 자체가 목표 카메라 시점(눈 위치 + 시선 방향)을 정의한다.
//   조각 판넬들은 서로 다른 Depth에 원근 비례로 자동 생성되어 목표 시점에서 하나의 액자 사진으로 맞물린다.
//   플레이어가 허용 범위 안에서 움직임을 멈추면 정확한 목표 시점으로 부드럽게 보정된 뒤,
//   AlignHoldDuration 동안 가만히 있으면 아무 화면 변화 없이 사진 내부가 실제 3D 맵으로 실체화된다.
UCLASS()
class APerspectivePhotoActor : public AActor
{
	GENERATED_BODY()

public:
	APerspectivePhotoActor();
	~APerspectivePhotoActor() override;

	void PostConstruct() override;
	void PostDuplicate(bool bDuplicateForPIE) override;
	void PostEditChangeProperty(const FProperty& Property) override;
	void RegisterAllComponents() override;
	using Super::Serialize;
	void Serialize(FStructuredArchive::FRecord Record) override;

	void BeginPlay() override;
	void EndPlay() override;
	void RemoveOwnedComponent(UActorComponent* Component) override;

	// 조각 판넬 메시/컴포넌트를 현재 프로퍼티에 맞춰 다시 생성한다
	void RebuildFragments();

	// 목표 시점(ViewpointRoot)에서 실체화될 3D 맵을 오프스크린 렌더링해 판넬 텍스처로 입힌다
	bool CaptureSceneFromViewpoint();

	// PIE 첫 프레임 렌더 설정 반영 후 지연 캡처를 처리한다
	void TickPendingCapture();

	// 목표 시점 Transform (눈 위치 + 회전)
	FTransform GetTargetViewTransform() const;

	// 자동 보정 진입 범위(어느 정도 어그러진 상태) 안에 있는지 검사한다
	bool IsWithinEntryTolerance(const FMinimalViewInfo& View) const;

	// 자동 보정이 완료되어 0 오차에 가깝게 딱 맞물렸는지 검사한다
	bool IsExactlyAligned(const FMinimalViewInfo& View) const;

	// 완벽 정렬 유지 타이머를 누적/리셋한다. AlignHoldDuration 도달 시 true 반환
	bool AdvanceAlignmentHold(float DeltaTime);
	void ResetAlignmentHold() { AlignElapsed = 0.0f; }

	// 실체화 상태를 전환한다 (true: 사진 면 숨김 + 대상 3D 액터 활성화, false: 사진 면 복원 + 대상 3D 액터 숨김)
	void SetMaterialized(bool bInMaterialized);
	bool IsMaterialized() const { return bMaterialized; }
	bool IsTargetActor(const AActor* Actor) const;
	float GetAlignmentProgress() const;
	FFrustumPlanes BuildWorldCutVolume() const;

	// true면 목표 시점에서 실제 3D 맵을 자동 캡처해 판넬에 입힌다 (false면 ImagePath 사용)
	UPROPERTY(EditAnywhere)
	bool bAutoCaptureScene = true;

	// 자동 캡처 텍스처 가로 해상도 (px)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 256, ClampMax = 2048, Delta = 64))
	int32 CaptureWidth = 1024;

	// bAutoCaptureScene이 false이거나 캡처 전 폴백으로 쓸 사진 텍스처 경로
	UPROPERTY(EditAnywhere)
	FString ImagePath = "";

	// 기준 프레임 거리(cm) 및 크기(cm)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 50, Delta = 5))
	float FrameDistance = 300.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 20, Delta = 5))
	float FrameWidth = 240.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 20, Delta = 5))
	float FrameHeight = 160.0f;

	// 외곽 액자 테두리 폭(기준 프레임 기준 cm), 판넬 두께(cm), 지지대 바닥 로컬 Z(cm)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 0, Delta = 1))
	float FrameBorder = 14.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 1, Delta = 0.5))
	float BoardThickness = 5.0f;

	UPROPERTY(EditAnywhere, meta = (Delta = 5))
	float PostFloorLocalZ = -165.0f;

	UPROPERTY(EditAnywhere, Type = LinearColor)
	FVector4 WoodColor = FVector4(0.45f, 0.31f, 0.20f, 1.0f);

	// true면 실체화 시 사진 면만 사라지고 속이 빈 바깥 나무 액자 테두리·지지대는 유지되어
	// 정지 상태에서는 화면이 단 1픽셀도 바뀌지 않고 움직이는 순간 3D 깊이감이 드러난다
	UPROPERTY(EditAnywhere)
	bool bKeepFrameOnMaterialize = true;

	// 깊이·UV 영역별 사진 조각 목록
	UPROPERTY(EditAnywhere)
	TArray<FPerspectiveFragmentDesc> Fragments;

	// 실체화 시 활성화할 레벨 내 3D 액터 이름 목록
	UPROPERTY(EditAnywhere)
	TArray<FString> TargetActorNames;

	// 자동 보정 진입 허용 범위 (수평 거리 cm, 높이 차 cm, 시선 각도 도)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 1, Delta = 1))
	float PositionTolerance = 50.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 1, Delta = 1))
	float HeightTolerance = 35.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 0.5, ClampMax = 45, Delta = 0.5))
	float AngleToleranceDeg = 10.0f;

	// 자동 보정 카메라 이동·회전 속도 (지수 보간 계수)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 1, ClampMax = 30, Delta = 0.5))
	float SnapLerpSpeed = 8.0f;

	// 정확히 맞춰진 상태에서 움직이지 않고 유지해야 하는 시간 (초)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 0, ClampMax = 10, Delta = 0.1))
	float AlignHoldDuration = 0.75f;

	// true면 실체화 시 기준 프레임 절두체 안의 기존 UPhotoCuttableComponent 대상도 함께 잘라낸다
	UPROPERTY(EditAnywhere)
	bool bCutWorldInFrustum = false;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 10, Delta = 10))
	float CutNearDepth = 50.0f;

	UPROPERTY(EditAnywhere, meta = (ClampMin = 50, Delta = 20))
	float CutFarDepth = 1200.0f;

	bool ShouldSerializeComponent(const UActorComponent* Component) const override;

private:
	struct FTargetPrimitiveBackup
	{
		UPrimitiveComponent* Primitive = nullptr;
		bool bVisible = true;
		bool bHiddenInGame = false;
		ECollisionEnabled CollisionEnabled = ECollisionEnabled::QueryAndPhysics;
		bool bSimulatePhysics = false;
	};

	struct FTargetActorBackup
	{
		TWeakObjectPtr<AActor> Actor;
		bool bActorEnableCollision = true;
		TArray<FTargetPrimitiveBackup> Primitives;
	};

	void ClearFragments();
	void ClearCapturedTexture();
	void EnsureDefaultFragments();
	void RefreshMaterials();
	void CacheAndHideTargetActors();
	void ApplyTargetsVisible(bool bVisible);
	void ApplyTargetsVisualOnly(bool bVisible);
	void ApplyFragmentsVisible(bool bPictureVisible, bool bFrameVisible);

	USceneComponent* ViewpointRoot = nullptr;
	TArray<UStaticMeshComponent*> FragmentPictureComponents;
	TArray<UStaticMeshComponent*> FragmentFrameComponents;
	TArray<TWeakObjectPtr<UStaticMesh>> FragmentMeshes;
	TArray<FTargetActorBackup> TargetBackups;
	TWeakObjectPtr<UMaterial> PictureMaterial;
	TWeakObjectPtr<UMaterial> WoodMaterial;
	TWeakObjectPtr<UTexture2D> LoadedTexture;
	TWeakObjectPtr<UTexture2D> CapturedSceneTexture;
	float AlignElapsed = 0.0f;
	int32 PendingCaptureFrames = 0;
	bool bFragmentsDirty = true;
	bool bMaterialized = false;
	bool bTargetsCached = false;
};
