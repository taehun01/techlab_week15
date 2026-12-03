#include "EnginePCH.h"
#include "Gameplay/Moon/MoonPlayerController.h"
#include "GameFramework/WheeledVehicle.h"

void AMoonPlayerController::ProcessPlayerInput(float DeltaTime)
{
	// 포토 모드는 마우스와 휠을 자기 카메라에 쓰므로 그대로 넘긴다.
	if (IsPhotoModeActive())
	{
		Super::ProcessPlayerInput(DeltaTime);
		return;
	}

	if (AWheeledVehicle* Vehicle = Cast<AWheeledVehicle>(GetPawn()))
	{
		// 마우스는 ControlRotation 대신 차 카메라를 돌린다. 부모가 같은 값을 다시 쓰지 않게 여기서 비운다.
		Vehicle->AddCameraOrbitInput(MouseAxisX * OrbitSensitivity, MouseAxisY * OrbitSensitivity);
		MouseAxisX = MouseAxisY = 0.0f;
		// 휠을 위로 굴리면(+) 당긴다.
		Vehicle->AddCameraZoomInput(ConsumeMouseWheel());
	}

	// WASD 이동 입력은 부모가 처리한다.
	Super::ProcessPlayerInput(DeltaTime);
}
