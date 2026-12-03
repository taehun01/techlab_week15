#pragma once

#include "GameFramework/PlayerController.h"
#include "Math/Vector2.h"
#include "MyPlayerController.generated.h"

UCLASS()
class AMyPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	void Tick(float DeltaTime) override;
	void ProcessPlayerInput(float DeltaTime) override;
	void InputAxis(EGameInputAxis Axis, float Delta) override;
	class UCameraModifier_Photo* GetPhotoModifier(bool bCreate);
	bool IsPhotoModeActive();
	bool HandlePhotoKey(int32 Key);
	// F6: 테스트 카메라 셰이크 재생, F7: 모든 셰이크 정지 (게임 디버그 키)
	bool HandleCameraShakeTestKey(int32 Key);
	void InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition = nullptr) override;

protected:
	// 포토 모드에서는 우클릭을 카메라 입력으로 쓰므로 월드 클릭을 받지 않는다.
	bool CanAcceptWorldClick() const override;
};
