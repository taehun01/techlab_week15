#pragma once

#include "Gameplay/MyPlayerController.h"
#include "MoonPlayerController.generated.h"

// Moon 레벨 컨트롤러. 차량 조작(WASD, Space 핸드브레이크, R 되돌리기)과 포토 모드는 AMyPlayerController를 그대로 쓰고,
// 차를 타고 있을 때 마우스 이동은 추적 카메라를 차 주위로 돌리고 휠은 카메라를 당기거나 민다.
UCLASS()
class AMoonPlayerController : public AMyPlayerController
{
	GENERATED_BODY()

public:
	void ProcessPlayerInput(float DeltaTime) override;

	// 마우스 1 단위당 카메라 회전(도). 기본 LookSensitivity와 같은 크기에서 시작한다.
	UPROPERTY(EditAnywhere)
	float OrbitSensitivity = 0.15f;
};
