#include "EnginePCH.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include <cstring>
#include "GameFramework/DefaultPawn.h"
#include "GameFramework/Actor/PortalActor.h"
#include "GameFramework/Character.h"
#include "Components/CapsuleComponent.h"
#include "Navigation/NavigationSystem.h"

APlayerController::APlayerController()
    : ControlRotation(FRotator::Identitiy)
{
	PrimaryActorTick.bCanEverTick = true;
	PathFollowingComponent = CreateDefaultSubobject<UPathFollowingComponent>("PathFollowingComponent");
}

void APlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	ProcessPlayerInput(DeltaTime);
}

void APlayerController::ProcessPlayerInput(float DeltaTime)
{
	if (IsPortalTransitionActive())
	{
		MouseAxisX = MouseAxisY = 0.0f;
		return;
	}
	if (!PossessedPawn)
		return;
	float Forward = static_cast<float>(bKeyDown[static_cast<int32>(EKeyCode::W)]) -
	                static_cast<float>(bKeyDown[static_cast<int32>(EKeyCode::S)]);
	float Right = static_cast<float>(bKeyDown[static_cast<int32>(EKeyCode::D)]) -
	              static_cast<float>(bKeyDown[static_cast<int32>(EKeyCode::A)]);

	PossessedPawn->AddControllerYawInput(MouseAxisX * LookSensitivity);
	PossessedPawn->AddControllerPitchInput(MouseAxisY * LookSensitivity);

	// ControlRotation 업데이트
	ControlRotation.Yaw += MouseAxisX * LookSensitivity;
	ControlRotation.Pitch = FMath::Clamp(
	    ControlRotation.Pitch + MouseAxisY * LookSensitivity,
	    -89.9f, 89.9f);

	MouseAxisX = MouseAxisY = 0.0f;
	// 이동 입력 무시는 WASD 키 입력만 막는다 (UE SetIgnoreMoveInput). 경로 따라가기는 입력이 아니라 계속 움직인다.
	// (예: 가렌 데모는 W/D를 스킬 키로 쓰려고 이동 입력을 막지만 우클릭 길찾기 이동은 해야 한다)
	if (IsMoveInputIgnored())
	{
		Forward = 0.0f;
		Right = 0.0f;
	}

	if (IsFollowingPath())
	{
		if (Forward != 0.0f || Right != 0.0f)
		{
			StopFollowingPath();
		}
		else
		{
			const FVector Direction = PathFollowingComponent->Update(PossessedPawn->GetActorLocation(), DeltaTime);
			if (IsFollowingPath())
				PossessedPawn->AddMovementInput(Direction);
			else if (GetPathFollowStatus() == ENavigationPathFollowStatus::Blocked)
				KRS_LOG(Warning, "[NavMesh] 이동 중 막힘: 자동 이동을 중지했습니다.");
			else if (GetPathFollowStatus() == ENavigationPathFollowStatus::ReachedPartialEnd)
				KRS_LOG(Info, "[NavMesh] 부분 경로의 끝에 도착했습니다.");
			return;
		}
	}

	const FQuat Rotation = PossessedPawn->GetMovementInputRotation().Quaternion();
	// UE와 같이 축 값(-1~1)만 넘긴다. DeltaTime은 입력을 소비해 실제로 움직이는 쪽(MovementComponent / Pawn Tick)이 곱한다.
	if (Forward != 0.0f)
		PossessedPawn->AddMovementInput(Rotation.GetForwardVector(), Forward);
	if (Right != 0.0f)
		PossessedPawn->AddMovementInput(Rotation.GetRightVector(), Right);
	if (!IsMoveInputIgnored() && Cast<ADefaultPawn>(PossessedPawn))
	{
		const float Up = static_cast<float>(bKeyDown[static_cast<int32>(EKeyCode::E)] && !bPortalConsumedUpKey) -
		                 static_cast<float>(bKeyDown[static_cast<int32>(EKeyCode::Q)]);
		if (Up != 0.0f)
			PossessedPawn->AddMovementInput(FVector(0, 0, 1), Up);
	}
}

void APlayerController::SetIgnoreMoveInput(bool bNewMoveInput)
{
	IgnoreMoveInput = bNewMoveInput ? IgnoreMoveInput + 1 : (std::max)(IgnoreMoveInput - 1, 0);
}

void APlayerController::Possess(APawn* InPawn)
{
	if (PossessedPawn == InPawn)
		return;
	UnPossess();
	PossessedPawn = InPawn;
	if (PossessedPawn)
	{
		PossessedPawn->PossessedBy(this);
		ControlRotation = PossessedPawn->GetActorRotation();
	}
	if (PlayerCameraManager)
		PlayerCameraManager->SetViewTarget(PossessedPawn);
}

void APlayerController::UnPossess()
{
	ActivePortal.Reset();
	StopFollowingPath();
	if (PossessedPawn)
		PossessedPawn->UnPossessed();
	PossessedPawn = nullptr;
}

bool APlayerController::RequestFollowPath(const TArray<FVector>& WorldPath, float AcceptanceRadius, bool bPartial)
{
	const ACharacter* Character = Cast<ACharacter>(PossessedPawn);
	return Character && Character->CharacterMovementComponent &&
		PathFollowingComponent->SetPath(WorldPath, AcceptanceRadius, bPartial);
}

void APlayerController::StopFollowingPath()
{
	PathFollowingComponent->Reset();
}

FNavigationPathResult APlayerController::MoveToLocation(const FVector& Goal, float AcceptanceRadius,
	const FNavQueryExtent* GoalExtent)
{
	FNavigationPathResult Result;
	const auto* Character = Cast<ACharacter>(PossessedPawn);
	if (!Character || !Character->CapsuleComponent)
	{
		Result.Status = ENavigationQueryResult::Error;
		Result.FailedAt = "no possessed character";
		return Result;
	}
	if (auto* Navigation = UNavigationSystemV1::GetCurrent(GetWorld()))
	{
		FVector Start = Character->GetActorLocation();
		const float HalfHeight = Character->CapsuleComponent->GetScaledCapsuleHalfHeight();
		Start.Z -= HalfHeight;
		// 캡슐 크기에 맞는 에이전트의 내비메시로 질의한다.
		FNavAgentProperties QueryAgent;
		QueryAgent.Radius = Character->CapsuleComponent->GetScaledCapsuleRadius();
		QueryAgent.Height = HalfHeight * 2.0f;
		Result = Navigation->FindPathToLocationSynchronously(Start, Goal, QueryAgent, GoalExtent);
		const bool bPartial = Result.Status == ENavigationQueryResult::PartialPath;
		if (Result.Status == ENavigationQueryResult::Success || bPartial)
		{
			if (RequestFollowPath(Result.PathPoints, AcceptanceRadius, bPartial))
				return Result;
			Result.Status = ENavigationQueryResult::Error;
			Result.FailedAt = "RequestFollowPath";
		}
	}
	StopFollowingPath();
	return Result;
}

void APlayerController::GetAudioListenerPosition(FVector& OutLocation, FVector& OutFrontDir, FVector& OutRightDir) const
{
	FQuat Rotation = FQuat::Identity();
	OutLocation = FVector::ZeroVector;
	if (PlayerCameraManager)
	{
		const FMinimalViewInfo& POV = PlayerCameraManager->GetCameraCachePOV();
		OutLocation = POV.Location;
		Rotation = POV.Rotation.Quaternion();
	}
	else if (PossessedPawn)
	{
		OutLocation = PossessedPawn->GetActorLocation();
		Rotation = PossessedPawn->GetActorQuat();
	}
	OutFrontDir = Rotation.GetForwardVector();
	OutRightDir = Rotation.GetRightVector();
}

void APlayerController::ResetFrameInput()
{
	// 지난 프레임의 미소비 클릭이 나중에 실행되지 않도록 정리
	PendingCursorClick.Reset();
	PendingMouseWheel = 0.0f;
}

void APlayerController::SetWorldClickEnabled(bool bEnabled)
{
	bWorldClickEnabled = bEnabled;
	if (!bEnabled)
		PendingCursorClick.Reset();
}

TOptional<FVector2> APlayerController::ConsumeCursorClick()
{
	// 같은 클릭으로 레이를 반복해서 쏘지 않도록 반환 전에 슬롯 정리
	const TOptional<FVector2> Click = PendingCursorClick;
	PendingCursorClick.Reset();
	return Click;
}

float APlayerController::ConsumeMouseWheel()
{
	constexpr float WheelNotch = 120.0f;
	const float Notches = PendingMouseWheel / WheelNotch;
	PendingMouseWheel = 0.0f;
	return Notches;
}

void APlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	if (Key < 0 || Key >= 256)
		return;
	const bool bJustPressed = bDown && !bKeyDown[Key];
	bKeyDown[Key] = bDown;
	if (Key == static_cast<int32>(EKeyCode::E) && Cast<ADefaultPawn>(PossessedPawn))
	{
		if (bJustPressed)
			bPortalConsumedUpKey = APortalActor::TryTeleportPlayer(*this);
		else if (!bDown)
			bPortalConsumedUpKey = false;
	}
	if (IsPortalTransitionActive())
		return;

	if (bJustPressed && Key == static_cast<int32>(EKeyCode::RButton) && bWorldClickEnabled && CanAcceptWorldClick())
	{
		// 화면 안에서 누른 우클릭 좌표를 이번 스크립트 틱까지 보관
		const UWorld* World = GetWorld();
		if (ViewportPosition && World && !World->IsPaused())
			PendingCursorClick.Emplace(*ViewportPosition);
		return;
	}
}

void APlayerController::InputAxis(EGameInputAxis Axis, float Delta)
{
	if (IsPortalTransitionActive())
		return;
	// 휠은 시점 회전이 아니므로 SetIgnoreLookInput(true) 중에도 받는다 (탑다운 줌 등)
	if (Axis == EGameInputAxis::MouseWheel)
	{
		PendingMouseWheel += Delta;
		return;
	}
	if (IgnoreLookInput > 0)
		return;
	if (Axis == EGameInputAxis::MouseX)
		MouseAxisX += Delta;
	else if (Axis == EGameInputAxis::MouseY)
		MouseAxisY += Delta;
}

void APlayerController::ClearInputState()
{
	std::memset(bKeyDown, 0, sizeof(bKeyDown));
	bPortalConsumedUpKey = false;
	MouseAxisX = MouseAxisY = 0.0f;
	ResetFrameInput();
}
void APlayerController::SpawnPlayerCameraManager()
{
	// 중복생성방지
	if (PlayerCameraManager || !GetWorld())
		return;

	PlayerCameraManager = GetWorld()->SpawnActor<APlayerCameraManager>();
	PlayerCameraManager->InitializeFor(this);
}
void APlayerController::UpdateCameraManager(float DeltaTime)
{
	if (APortalActor* Portal = ActivePortal.Get())
	{
		if (!Portal->UpdateTeleport(*this, DeltaTime))
			ActivePortal.Reset();
	}
	if (PlayerCameraManager)
	{
		PlayerCameraManager->UpdateCamera(DeltaTime);
	}
}

// 포탈 접근이 끝날 때까지 일반 조작 입력을 잠근다.
bool APlayerController::IsPortalTransitionActive() const
{
	return ActivePortal.IsValid();
}

void APlayerController::SetIgnoreLookInput(bool bIgnore)
{
	// 기존 이동 입력 차단과 같은 방식으로 요청 횟수 관리
	IgnoreLookInput = bIgnore ? IgnoreLookInput + 1 : (std::max)(IgnoreLookInput - 1, 0);
	if (bIgnore)
	{
		// 차단 전에 들어온 이동량이 다음 틱에서 카메라를 돌리지 않도록 초기화
		MouseAxisX = MouseAxisY = 0.0f;
	}
}

void APlayerController::SetCinematicMode(bool bEnable)
{
	if (bCinematicMode == bEnable)
		return;
	bCinematicMode = bEnable;
	SetIgnoreMoveInput(bEnable);
	SetIgnoreLookInput(bEnable);
	ClearInputState();
}

void APlayerController::SetControlRotation(const FRotator& NewRotation)
{
	ControlRotation = NewRotation;
	if (PossessedPawn && PossessedPawn->GetRootComponent())
	{
		PossessedPawn->GetRootComponent()->SetWorldRotation(FRotator(0.0f, NewRotation.Yaw, 0.0f), false);
	}
}
