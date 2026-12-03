#pragma once

#include "GameFramework/Pawn.h"
#include "WheeledVehicle.generated.h"

class UBoxComponent;
class USceneComponent;
class UStaticMeshComponent;
class UWheeledVehicleMovementComponent;
class USpringArmComponent;
class UCameraComponent;

// UE4 AWheeledVehicle 대응 (PhysX 시절). 바퀴 달린 차량 Pawn의 공통 부모.
//
// 구성 (UE4는 스켈레탈 메시 하나가 섀시이자 모양이고 바퀴는 본이다. 지금은 아래처럼 나눈다):
//   Chassis (박스 충돌, 루트): 물리 섀시. 스케일이 1이라 바퀴 자세를 그대로 쓸 수 있다.
//   Mesh (스태틱 메시): 시각용 차체. 메시는 자식 클래스가 정한다. 충돌 없음.
//   WheelRoot_* + Wheel_* : 바퀴 4개. Root가 물리 결과의 자세를 따르고, 바퀴 메시가 그 아래에서 눕고 크기를 맞춘다.
//     바퀴 메시는 엔진 Cylinder와 같은 규격(축 Z, 반지름 100cm, 폭 100cm, 원점 = 바퀴 중심)이어야 한다.
//   SpringArm + Camera: 추적 카메라
// 움직임은 UWheeledVehicleMovementComponent가 맡는다.
//
// 차의 모양은 자식 클래스가 만든다 (ASimpleVehicle: 상자 승용차, ARover: 월면차).
// 엔진은 메커니즘만 준다. 조작 키, HUD, 차 종류(프리셋) 같은 게임 규칙은 여기 없고
// 게임 쪽 Lua 스크립트(Content/Scripts/Vehicle)가 SetThrottle 같은 Lua API로 정한다.
UCLASS()
class AWheeledVehicle : public APawn
{
	GENERATED_BODY()
public:
	AWheeledVehicle();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	// UE4 AWheeledVehicle::GetMesh / GetVehicleMovement. GetMesh는 시각용 차체다.
	UStaticMeshComponent* GetMesh() const { return Mesh; }
	UBoxComponent* GetChassis() const { return Chassis; }
	UWheeledVehicleMovementComponent* GetVehicleMovementComponent() const { return VehicleMovement; }

	virtual FVector GetVelocity() const override;

	// 차체 도색 색을 바꾼다. 도색할 부위는 자식 클래스가 정한다 (기본은 아무 일도 하지 않는다).
	virtual void SetBodyColor(const FLinearColor& Color) {}

	// 추적 카메라를 차 주위로 돌린다 (도). Yaw는 차 진행 방향 기준 오프셋, Pitch는 +가 내려다본다.
	// 컨트롤러가 마우스 입력으로 부른다. ControlRotation은 쓰지 않는다 (차가 돌면 카메라도 같이 돈다).
	void AddCameraOrbitInput(float YawDelta, float PitchDelta);
	// 휠 칸 수만큼 카메라를 당기거나(+) 민다(-).
	void AddCameraZoomInput(float Notches);

	UPROPERTY(EditAnywhere)
	float CameraMinPitch = -20.0f;
	UPROPERTY(EditAnywhere)
	float CameraMaxPitch = 75.0f;
	UPROPERTY(EditAnywhere)
	float CameraMinArmLength = 250.0f;
	UPROPERTY(EditAnywhere)
	float CameraMaxArmLength = 3000.0f;

	static constexpr int32 NumWheels = 4;
	// 바퀴 메시 규격. ApplyWheelRestPose가 이 크기를 기준으로 ShapeRadius/ShapeWidth에 맞춰 늘린다.
	static constexpr float WheelMeshRadius = 100.0f;
	static constexpr float WheelMeshWidth = 100.0f;

protected:
	// 설정(WheelSetups)의 바퀴 위치와 크기를 화면 바퀴에 맞춘다. 물리 결과가 오기 전의 정지 자세다.
	// 자식 클래스가 생성자에서 WheelSetups를 바꿨으면 다시 호출한다.
	void ApplyWheelRestPose();
	// 물리 결과(바퀴 상태)의 자세를 화면 바퀴에 적용한다. 매 Tick 호출된다.
	// 바퀴를 따라 움직여야 하는 부품(펜더 등)이 있으면 자식 클래스가 Super 호출 뒤에 맞춘다.
	virtual void UpdateWheelVisuals();

	UBoxComponent* Chassis = nullptr;
	UStaticMeshComponent* Mesh = nullptr;
	UWheeledVehicleMovementComponent* VehicleMovement = nullptr;
	// 바퀴 4개: 앞왼쪽, 앞오른쪽, 뒤왼쪽, 뒤오른쪽
	USceneComponent* WheelRoots[NumWheels] = {};
	UStaticMeshComponent* WheelMeshes[NumWheels] = {};
	// 추적 카메라 (UE 차량 템플릿의 SpringArm + Camera 구성)
	USpringArmComponent* SpringArm = nullptr;
	UCameraComponent* Camera = nullptr;

private:
	// 화면 바퀴를 맞춘 시점의 설정 번호. 설정이 통째로 바뀌면 달라져서 다시 맞춘다.
	uint32 AppliedSetupRevision = 0;
};
