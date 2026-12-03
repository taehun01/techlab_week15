#include "EnginePCH.h"
#include "Gameplay/MyPlayerController.h"
#include "Camera/CameraModifier_Photo.h"
#include "Camera/PlayerCameraManager.h"
#include "Camera/CameraShakeBase.h"
#include "UI/ViewfinderWidget.h"
#include "Gameplay/MyCharacter.h"
#include "GameFramework/WheeledVehicle.h"
#include "Components/WheeledVehicleMovementComponent.h"
#include "Engine/World.h"

namespace
{
	constexpr float PhotoZoomSpeedMm = 40.0f; // Z/X를 누르고 있을 때 초당 렌즈 길이 변화
	constexpr float WheelNotch = 120.0f;      // WM_MOUSEWHEEL 한 칸
}

void AMyPlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (!IsPhotoModeActive()) return;
	const float Zoom = static_cast<float>(IsKeyDown(static_cast<int32>(EKeyCode::X))) -
		static_cast<float>(IsKeyDown(static_cast<int32>(EKeyCode::Z)));
	if (Zoom != 0.0f)
		GetPhotoModifier(false)->AdjustZoom(Zoom * PhotoZoomSpeedMm * DeltaTime);
}

void AMyPlayerController::ProcessPlayerInput(float DeltaTime)
{
	UCameraModifier_Photo* Photo = GetPhotoModifier(false);
	if (!Photo || !Photo->IsPhotoModeActive())
	{
		Super::ProcessPlayerInput(DeltaTime);
		return;
	}

	const auto Axis = [this](EKeyCode Positive, EKeyCode Negative)
	{
		return static_cast<float>(IsKeyDown(static_cast<int32>(Positive))) -
			static_cast<float>(IsKeyDown(static_cast<int32>(Negative)));
	};
	// 캐릭터에는 이동 입력을 주지 않으므로 그 자리에 서 있고, ControlRotation도 그대로라 나오면 원래 시점으로 돌아간다
	const FVector Move(Axis(EKeyCode::W, EKeyCode::S), Axis(EKeyCode::D, EKeyCode::A), Axis(EKeyCode::E, EKeyCode::Q));
	Photo->AddFreeCameraInput(Move, MouseAxisX * LookSensitivity, MouseAxisY * LookSensitivity,
		IsKeyDown(static_cast<int32>(EKeyCode::Shift)));
	MouseAxisX = MouseAxisY = 0.0f;
}

void AMyPlayerController::InputAxis(EGameInputAxis Axis, float Delta)
{
	Super::InputAxis(Axis, Delta);

	if (Axis == EGameInputAxis::MouseWheel && Delta != 0.0f && IsPhotoModeActive())
		GetPhotoModifier(false)->AdjustFocus(Delta / WheelNotch);
}

UCameraModifier_Photo* AMyPlayerController::GetPhotoModifier(bool bCreate)
{
	APlayerCameraManager* PCM = GetCameraManager();
	if (!PCM) return nullptr;

	auto* Modifier = static_cast<UCameraModifier_Photo*>(
		PCM->FindCameraModifierByClass(UCameraModifier_Photo::StaticClass()));
	if (!Modifier && bCreate)
	{
		Modifier = NewObject<UCameraModifier_Photo>(PCM);
		PCM->AddCameraModifier(Modifier);

		// 뷰파인더는 모디파이어 상태를 매 프레임 직접 읽으므로 여기서 포인터를 들고 있지 않는다.
		// PIE가 끝나면 뷰포트가 위젯을 지운다
		UViewfinderWidget* Viewfinder = NewObject<UViewfinderWidget>();
		Viewfinder->SetOwningWorld(GetWorld());
		Viewfinder->AddToViewport(100);
	}
	return Modifier;
}

bool AMyPlayerController::IsPhotoModeActive()
{
	UCameraModifier_Photo* Photo = GetPhotoModifier(false);
	return Photo && Photo->IsPhotoModeActive();
}

bool AMyPlayerController::HandlePhotoKey(int32 Key)
{
	if (Key == static_cast<int32>(EKeyCode::C))
	{
		if (UCameraModifier_Photo* Photo = GetPhotoModifier(true))
			Photo->TogglePhotoMode();
		return true;
	}

	if (!IsPhotoModeActive()) return false;
	UCameraModifier_Photo* Photo = GetPhotoModifier(false);

	// 위/아래: 조리개를 열고 조인다. 오른쪽/왼쪽: 셔터를 빠르게/느리게
	if (Key == static_cast<int32>(EKeyCode::Up))    { Photo->StepAperture(-1); return true; }
	if (Key == static_cast<int32>(EKeyCode::Down))  { Photo->StepAperture(+1); return true; }
	if (Key == static_cast<int32>(EKeyCode::Right)) { Photo->StepShutter(+1);  return true; }
	if (Key == static_cast<int32>(EKeyCode::Left))  { Photo->StepShutter(-1);  return true; }
	// F: AF를 다시 켜거나 끈다 (휠을 돌리면 MF로 넘어간다)
	if (Key == static_cast<int32>(EKeyCode::F))     { Photo->ToggleAutoFocus(); return true; }
	// G: 자동 노출(AE)과 수동 노출을 바꾼다
	if (Key == static_cast<int32>(EKeyCode::G))     { Photo->ToggleAutoExposure(); return true; }
	// H: 35mm 한 컷(3:2)과 하프 프레임(3:4 세로)을 바꾼다
	if (Key == static_cast<int32>(EKeyCode::H))     { Photo->ToggleHalfFrame(); return true; }

	if (Key == static_cast<int32>(EKeyCode::LButton))
	{
		Photo->TriggerShutter();
		return true;
	}
	// 카메라를 들고 있는 동안 점프와 차량 되돌리기 입력을 막는다 (Q/E는 카메라 위아래로 쓴다)
	if (Key == static_cast<int32>(EKeyCode::RButton) || Key == static_cast<int32>(EKeyCode::Space) ||
		Key == static_cast<int32>(EKeyCode::E) || Key == static_cast<int32>(EKeyCode::R))
		return true;
	return false;
}

bool AMyPlayerController::HandleCameraShakeTestKey(int32 Key)
{
	APlayerCameraManager* PCM = GetCameraManager();
	if (!PCM)
		return false;

	if (Key == static_cast<int32>(EKeyCode::F6))
	{
		// 이전 테스트를 끊고 새로 실행한다.
		PCM->StopAllCameraShakes(true);
		UCameraShakeBase* Shake = PCM->StartCameraShake(UCameraShakeBase::StaticClass(), 1.0f);
		if (!Shake)
			return true;

		// 테스트용 설정은 CDO가 아니라 이번 인스턴스에만 적용한다. CDO를 바꾸면 이후 모든 Shake의 기본값이 바뀐다.
		Shake->Duration = 1.0f;
		Shake->BlendInTime = 0.05f;
		Shake->BlendOutTime = 0.3f;
		Shake->RotationPitch.Amplitude = 2.0f;
		Shake->RotationPitch.Frequency = 10.0f;
		Shake->RotationYaw.Amplitude = 1.0f;
		Shake->RotationYaw.Frequency = 13.0f;
		Shake->StartShake(1.0f); // 바뀐 Duration/진동 설정으로 위상과 블렌드를 다시 초기화한다.
		return true;
	}
	if (Key == static_cast<int32>(EKeyCode::F7))
	{
		PCM->StopAllCameraShakes(true);
		return true;
	}
	return false;
}

bool AMyPlayerController::CanAcceptWorldClick() const
{
	return !const_cast<AMyPlayerController*>(this)->IsPhotoModeActive();
}

void AMyPlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	// Super가 bKeyDown을 갱신하므로, 눌림 순간 판정은 호출 전에 이전 상태를 잡아 둔다
	const bool bJustPressed = bDown && !IsKeyDown(Key);
	const bool bJustReleased = !bDown && IsKeyDown(Key);
	Super::InputKey(Key, bDown, ViewportPosition);

	// 차량: Space 핸드브레이크 (누르는 동안). WASD는 AddMovementInput으로 이동 컴포넌트가 받는다.
	if (Key == static_cast<int32>(EKeyCode::Space) && (bJustPressed || bJustReleased) &&
		(!IsPhotoModeActive() || bJustReleased))
	{
		if (AWheeledVehicle* Vehicle = Cast<AWheeledVehicle>(GetPawn()))
		{
			if (UWheeledVehicleMovementComponent* VehicleMovement = Vehicle->GetVehicleMovementComponent())
				VehicleMovement->SetHandbrakeInput(bDown);
		}
	}


	if (!bJustPressed)
		return;

	if (HandlePhotoKey(Key)) return;
	if (HandleCameraShakeTestKey(Key)) return;

	// 월드 클릭(우클릭)은 APlayerController::InputKey가 처리한다.
	if (Key == static_cast<int32>(EKeyCode::RButton) && IsWorldClickEnabled())
		return;

	if (Key == static_cast<int32>(EKeyCode::LButton))
	{
		if (AMyCharacter* MyCharacter = Cast<AMyCharacter>(GetPawn()))
		{
			MyCharacter->Attack();
		}
	}

	if (Key == static_cast<int32>(EKeyCode::Space))
	{
		// UE 템플릿처럼 모든 ACharacter가 점프한다. Jump는 virtual이라 AMyCharacter의 override(애님 IsJumping)도 그대로 탄다.
		if (ACharacter* Character = Cast<ACharacter>(GetPawn()))
		{
			Character->Jump();
		}
	}

	// 차량: R 차 되돌리기 (뒤집혔을 때)
	if (Key == static_cast<int32>(EKeyCode::R))
	{
		if (AWheeledVehicle* Vehicle = Cast<AWheeledVehicle>(GetPawn()))
		{
			if (UWheeledVehicleMovementComponent* VehicleMovement = Vehicle->GetVehicleMovementComponent())
				VehicleMovement->ResetVehicle();
		}
	}
}
