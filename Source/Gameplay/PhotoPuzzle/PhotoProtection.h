#pragma once

#include "Components/ActorComponent.h"
#include "Math/Transform.h"
#include "PhotoProtection.generated.h"

class AActor;
class UMaterial;
class UStaticMeshComponent;

// 촬영·파괴 면역 오브젝트 (#5)
//   액터에 이 컴포넌트를 붙이면 사진 퍼즐 규칙에서 보호된다. 텔레포터(출구), 특수 벽 등에 쓴다.
//   - bBlockCapture   : 사진에 찍히지 않는다 (시야는 그대로 가린다)
//   - bBlockOverwrite : 사진을 겹쳐 놓아도 덮어써 지워지지 않고 그대로 남는다 (배치는 막지 않는다)
//   - bShowProtectedLook : 보호 대상임을 알 수 있게 메시 색을 바꾼다
UCLASS()
class UPhotoProtectionComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UPhotoProtectionComponent();
	void BeginPlay() override;
	void EndPlay() override;
	void TickComponent(float DeltaTime) override;

	// 보호된 오브젝트가 다시 나타날 때 물감이 번져 돌아오는 복원 연출을 재생한다
	void TriggerBlockedEffect();

	UPROPERTY(EditAnywhere)
	bool bBlockCapture = true;

	UPROPERTY(EditAnywhere)
	bool bBlockOverwrite = true;

	UPROPERTY(EditAnywhere)
	bool bShowProtectedLook = true;

	// 보호 표시 색. 원래 색에 곱해진다
	UPROPERTY(EditAnywhere, Type = LinearColor)
	FVector4 ProtectedTint = FVector4(0.45f, 0.5f, 0.8f, 1.0f);

	// 물감 번짐 복원 연출 시간(초)
	UPROPERTY(EditAnywhere)
	float PaintRevealDuration = 0.75f;

private:
	void EnsureDynamicMaterials();

	TArray<UMaterial*> DynamicMaterials;
	float RevealElapsed = -1.0f;
};

namespace PhotoProtection
{
	const UPhotoProtectionComponent* Find(const AActor* Actor);
	UPhotoProtectionComponent* FindMutable(AActor* Actor);

	// 사진에 찍힐 수 있는지 (보호 컴포넌트가 없으면 true)
	bool CanCapture(const AActor* Actor);

	// 사진으로 덮어써 지울 수 있는지 (보호 컴포넌트가 없으면 true)
	bool CanOverwrite(const AActor* Actor);

	// 보호 차단 이펙트 재생 (보호 컴포넌트가 있을 때만 동작)
	void TriggerBlockedEffect(AActor* Actor);
}
