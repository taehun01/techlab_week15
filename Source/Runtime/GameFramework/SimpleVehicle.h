#pragma once

#include "GameFramework/WheeledVehicle.h"
#include "SimpleVehicle.generated.h"

class UStaticMeshComponent;

// 엔진 기본 도형(Cube, Cylinder)만으로 만든 빨간 상자 승용차. 에셋 없이 차량 물리를 시험할 때 쓴다.
//   Mesh + Cabin, Roof, Grille, Headlight_*, Taillight_*, Bumper_* : 상자로 만든 차체 (충돌 없음)
//   Wheel_* 는 Cylinder 타이어, WheelHub_*, WheelSpoke_* 는 타이어의 자식이라 크기와 구르는 회전을 같이 따른다.
UCLASS()
class ASimpleVehicle : public AWheeledVehicle
{
	GENERATED_BODY()
public:
	ASimpleVehicle();

	// 차체 도색(아래 차체와 지붕)의 색을 바꾼다. 유리, 라이트, 바퀴는 그대로다.
	virtual void SetBodyColor(const FLinearColor& Color) override;

private:
	UStaticMeshComponent* Roof = nullptr;
};
