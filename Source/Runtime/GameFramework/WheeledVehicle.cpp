#include "EnginePCH.h"
#include "GameFramework/WheeledVehicle.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/WheeledVehicleMovementComponent.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/SpringArmComponent.h"


namespace
{
	const char* const WheelRootNames[] = {"WheelRoot_FL", "WheelRoot_FR", "WheelRoot_RL", "WheelRoot_RR"};
	const char* const WheelMeshNames[] = {"Wheel_FL", "Wheel_FR", "Wheel_RL", "Wheel_RR"};
}

AWheeledVehicle::AWheeledVehicle()
{
	// 섀시: 박스 충돌이 루트다. 반 크기 (225, 90, 40)cm = 길이 450, 폭 180, 높이 80. 자식 클래스가 차 크기에 맞게 바꾼다.
	// 움직임 컴포넌트는 루트를 UpdatedComponent로 잡고, 루트의 스케일이 1이라 바퀴 자세를 그대로 쓸 수 있다.
	Chassis = CreateDefaultSubobject<UBoxComponent>("Chassis");
	SetRootComponent(Chassis);
	Chassis->BoxExtent = FVector(225.0f, 90.0f, 40.0f);
	// UE의 Vehicle 프리셋(Vehicle 채널). 시뮬레이션하는 바디라 땅과 충돌한다.
	Chassis->SetCollisionProfileName(FName("Vehicle"));
	Chassis->SetSimulatePhysics(true);
	// UShapeComponent는 겹침 감지용 기본값이라 중력이 꺼져 있다. 차 섀시는 떨어져야 하므로 켠다.
	Chassis->SetEnableGravity(true);

	// 시각용 차체 (충돌 없음). 어떤 메시를 쓸지는 자식 클래스가 정한다.
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>("Mesh");
	Mesh->SetupAttachment(Chassis);
	Mesh->SetCollisionProfileName(FName("NoCollision"));

	VehicleMovement = CreateDefaultSubobject<UWheeledVehicleMovementComponent>("VehicleMovement");

	// 바퀴 4개. Root는 물리 결과의 자세(서스펜션 이동, 조향, 구르는 회전)를 받는다.
	// 그 아래 메시는 바퀴 메시(축 Z)를 바퀴 축(Y)으로 눕히고 반지름과 폭에 맞게 키운다. 눕히는 일을 계층이 맡게 해서
	// 회전 합성 순서를 직접 계산하지 않는다. 메시 자체는 자식 클래스가 정한다.
	for (int32 Index = 0; Index < NumWheels; ++Index)
	{
		WheelRoots[Index] = CreateDefaultSubobject<USceneComponent>(WheelRootNames[Index]);
		WheelRoots[Index]->SetupAttachment(Chassis);

		WheelMeshes[Index] = CreateDefaultSubobject<UStaticMeshComponent>(WheelMeshNames[Index]);
		WheelMeshes[Index]->SetupAttachment(WheelRoots[Index]);
		WheelMeshes[Index]->SetRelativeRotation(FRotator(0.0f, 0.0f, 90.0f));
		WheelMeshes[Index]->SetCollisionProfileName(FName("NoCollision"));
	}

	// 추적 카메라. 스프링 암은 월드 좌표로 계산하고 자기 액터는 충돌에서 무시한다.
	// 암은 섀시의 Yaw만 따라가고(기울어져도 시점은 수평) 살짝 내려다본다.
	SpringArm = CreateDefaultSubobject<USpringArmComponent>("SpringArm");
	SpringArm->SetupAttachment(Chassis);
	// 뒤쪽 위에서 비스듬히 내려다본다. 차는 화면 아래쪽에, 앞 도로는 화면 가운데에 온다.
	// 이 엔진의 Pitch는 +가 아래를 본다 (FRotator::LookDirection: Pitch = atan2(-Z, 수평)). UE와 부호가 반대다.
	SpringArm->TargetArmLength = 700.0f;
	SpringArm->TargetOffset = FVector(0.0f, 0.0f, 120.0f);
	SpringArm->SetRelativeRotation(FRotator(22.0f, 0.0f, 0.0f));
	SpringArm->bUsePawnControlRotation = false;
	SpringArm->bInheritPitch = false;
	SpringArm->bInheritYaw = true;
	SpringArm->bInheritRoll = false;
	SpringArm->bEnableCameraRotationLag = true;
	SpringArm->CameraRotationLagSpeed = 4.0f;
	SpringArm->bDrawDebug = false;

	Camera = CreateDefaultSubobject<UCameraComponent>("Camera");
	Camera->SetupAttachment(SpringArm);
	Camera->SetExternalInputManaged(true);
	Camera->bUsePawnControlRotation = false;

	ApplyWheelRestPose();
}

void AWheeledVehicle::BeginPlay()
{
	Super::BeginPlay();
	// 에디터에서 바꾼 WheelSetups(위치, 반지름, 폭)를 플레이가 시작될 때 화면 바퀴에 반영한다.
	ApplyWheelRestPose();
	AppliedSetupRevision = VehicleMovement ? VehicleMovement->GetSetupRevision() : 0;
}

void AWheeledVehicle::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	// 설정이 통째로 바뀌어(NotifySetupChanged) 바퀴 크기와 위치가 달라졌으면 화면 바퀴를 다시 맞춘다.
	if (VehicleMovement && AppliedSetupRevision != VehicleMovement->GetSetupRevision())
	{
		ApplyWheelRestPose();
		AppliedSetupRevision = VehicleMovement->GetSetupRevision();
	}
	UpdateWheelVisuals();
}

void AWheeledVehicle::ApplyWheelRestPose()
{
	if (!VehicleMovement)
		return;
	const TArray<FWheelSetup>& Setups = VehicleMovement->WheelSetups;
	for (int32 Index = 0; Index < NumWheels && Index < Setups.Num(); ++Index)
	{
		const FWheelSetup& Setup = Setups[Index];
		if (WheelRoots[Index])
			WheelRoots[Index]->SetRelativeLocation(Setup.AdditionalOffset);
		if (WheelMeshes[Index])
		{
			// 바퀴 메시(반지름 100, 폭 100)의 반지름과 폭을 바퀴 설정 크기에 맞춘다.
			const float RadiusScale = Setup.Wheel.ShapeRadius / WheelMeshRadius;
			const float WidthScale = Setup.Wheel.ShapeWidth / WheelMeshWidth;
			WheelMeshes[Index]->SetRelativeScale3D(FVector(RadiusScale, RadiusScale, WidthScale));
		}
	}
}

void AWheeledVehicle::UpdateWheelVisuals()
{
	if (!VehicleMovement)
		return;
	const TArray<FVehicleWheelState>& States = VehicleMovement->GetWheelStates();
	// 차량 갱신 결과가 아직 없으면(플레이 시작 직후 등) 정지 자세 그대로 둔다.
	if (States.Num() < NumWheels)
		return;
	for (int32 Index = 0; Index < NumWheels; ++Index)
	{
		if (WheelRoots[Index])
			WheelRoots[Index]->SetTransform(States[Index].LocalPose);
	}
}

void AWheeledVehicle::AddCameraOrbitInput(float YawDelta, float PitchDelta)
{
	if (!SpringArm || (YawDelta == 0.0f && PitchDelta == 0.0f))
		return;
	// 스프링 암은 차의 Yaw만 물려받으므로(bInheritYaw) 상대 Yaw는 차 기준 오프셋, 상대 Pitch는 그대로 시선 Pitch다.
	FRotator Rotation = SpringArm->GetRelativeRotation();
	Rotation.Yaw += YawDelta;
	Rotation.Pitch = FMath::Clamp(Rotation.Pitch + PitchDelta, CameraMinPitch, CameraMaxPitch);
	Rotation.Roll = 0.0f;
	SpringArm->SetRelativeRotation(Rotation);
}

void AWheeledVehicle::AddCameraZoomInput(float Notches)
{
	if (!SpringArm || Notches == 0.0f)
		return;
	// 한 칸에 15%씩. 곱으로 바꿔서 가까울 때는 조금, 멀 때는 많이 움직인다.
	SpringArm->TargetArmLength = FMath::Clamp(SpringArm->TargetArmLength * std::pow(0.85f, Notches),
	                                          CameraMinArmLength, CameraMaxArmLength);
}

FVector AWheeledVehicle::GetVelocity() const
{
	return Chassis ? Chassis->GetPhysicsLinearVelocity() : FVector::ZeroVector;
}
