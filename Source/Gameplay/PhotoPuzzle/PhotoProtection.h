#pragma once

#include "Components/ActorComponent.h"
#include "Math/Transform.h"
#include "PhotoProtection.generated.h"

class AActor;
class UWorld;

// 촬영·파괴 면역 오브젝트 (#5)
//   액터에 이 컴포넌트를 붙이면 사진 퍼즐 규칙에서 보호된다. 텔레포터(출구), 특수 벽 등에 쓴다.
//   - bBlockCapture   : 사진에 찍히지 않는다 (시야는 그대로 가린다)
//   - bBlockOverwrite : 사진을 겹쳐 놓아도 지워지지 않는다. 겹치는 배치는 차단된다
//   - bShowProtectedLook : 보호 대상임을 알 수 있게 메시 색을 바꾼다
UCLASS()
class UPhotoProtectionComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	void BeginPlay() override;

	UPROPERTY(EditAnywhere)
	bool bBlockCapture = true;

	UPROPERTY(EditAnywhere)
	bool bBlockOverwrite = true;

	UPROPERTY(EditAnywhere)
	bool bShowProtectedLook = true;

	// 보호 표시 색. 원래 색에 곱해진다
	UPROPERTY(EditAnywhere, Type = LinearColor)
	FVector4 ProtectedTint = FVector4(0.45f, 0.5f, 0.8f, 1.0f);

private:
	void ApplyProtectedLook();
};

namespace PhotoProtection
{
	const UPhotoProtectionComponent* Find(const AActor* Actor);

	// 사진에 찍힐 수 있는지 (보호 컴포넌트가 없으면 true)
	bool CanCapture(const AActor* Actor);

	// 사진으로 덮어써 지울 수 있는지 (보호 컴포넌트가 없으면 true)
	bool CanOverwrite(const AActor* Actor);

	// 월드 기준 박스(Box 변환 + 반크기 Extent)와 겹치는, 덮어쓸 수 없는 보호 액터. 없으면 nullptr.
	// 트리거처럼 충돌 채널에 안 잡히는 것도 막기 위해 충돌 쿼리가 아니라 컴포넌트 경계로 판정한다
	const AActor* FindOverwriteBlocker(UWorld& World, const FTransform& Box, const FVector& Extent);
}
