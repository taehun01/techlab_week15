#pragma once

#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Actor.h"
#include "CatActor.generated.h"

// 가이드 고양이 메시: 재생 중인 애니메이션(Idle 등) 위에 머리 본만 플레이어 쪽으로 돌린다 (UE LookAt 노드와 같은 역할).
//   - 이 모델은 머리가 옆으로 꺾여 있어, 얼굴 방향은 얼굴 앞에 놓인 look 본(머리 → look)으로 정한다.
//   - 플레이어가 반경 밖이거나 몸 뒤쪽에 있으면 서서히 원래 애니메이션으로 돌아온다.
UCLASS()
class UCatMeshComponent : public USkeletalMeshComponent
{
	GENERATED_BODY()

public:
	// 이 거리(cm) 안에 플레이어가 있으면 쳐다본다
	UPROPERTY(EditAnywhere)
	float LookRadius = 600.0f;

	// 머리가 애니메이션 포즈에서 최대로 돌아가는 각도(도)
	UPROPERTY(EditAnywhere)
	float MaxHeadAngle = 75.0f;

	// 몸 정면 기준 이 각도(도)보다 뒤에 있으면 쳐다보지 않는다
	UPROPERTY(EditAnywhere)
	float MaxBodyAngle = 120.0f;

	// 쳐다보지 않을 때 머리를 늘 돌려 두는 기본 회전(도, 위쪽 축 기준, 액터 Yaw와 같은 방향).
	// 쳐다볼 때는 이 값과 상관없이 얼굴(look 본 방향)을 플레이어에게 맞춘다.
	// 이 모델의 얼굴은 몸 정면에서 -52°쯤 돌아가 있으니, 52를 주면 쉴 때 얼굴이 몸 정면을 본다
	UPROPERTY(EditAnywhere)
	float HeadRestYaw = 0.0f;

	// 쳐다보기 시작·끝낼 때의 전환 속도 (클수록 빠름)
	UPROPERTY(EditAnywhere)
	float BlendSpeed = 4.0f;

protected:
	void PostEvaluateAnimation(float DeltaTime) override;

private:
	bool CacheBones();

	int32 HeadIndex = -1;
	int32 NeckIndex = -1;
	int32 PelvisIndex = -1;
	FVector HeadLocalForward = FVector(1, 0, 0); // 머리 본 로컬 공간의 얼굴 방향
	FVector LastLookDirection = FVector::ZeroVector; // 컴포넌트 공간, 플레이어가 사라져도 이 방향으로 풀린다
	float LookWeight = 0.0f;
};

UCLASS()
class ACatActor : public AActor
{
	GENERATED_BODY()

public:
	ACatActor();

	UCatMeshComponent* GetCatMesh() const { return CatMesh; }

	static constexpr const char* DefaultMeshPath = "FBX/Cat/Cat.fbx.bin";
	static constexpr const char* DefaultIdlePath = "FBX/Cat/Cat_CatRig_Idle.anim.bin";
	// 필름 슬라이스 머티리얼 (가로 띠로 잘린 필름이 흐르는 모양)
	static constexpr const char* DefaultMaterialPath = "PhotoPuzzle/Cat/M_CatFilmSlice.mat";

private:
	// 메뉴에서 새로 놓을 때 쓸 메시·Idle·머티리얼. 씬에서 불러오면 저장된 값이 덮어쓴다
	void ApplyDefaultAssets();

	UCatMeshComponent* CatMesh = nullptr;
};
