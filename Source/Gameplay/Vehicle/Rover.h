#pragma once

#include "GameFramework/WheeledVehicle.h"
#include "Rover.generated.h"

class USceneComponent;
class USkeletalMeshComponent;
class UStaticMeshComponent;

// 달 레벨용 월면차 (Apollo LRV 형태). 메시는 Content/Moon/Rover/source의 FBX를 Static으로 임포트한 결과를 쓴다.
//   Rover_Body.fbx          -> FBX/Rover_Body/...            원점 = 바퀴 4개의 가운데, 차축 높이. 펜더는 빠져 있다
//   Rover_Wheel_L/R.fbx     -> FBX/Rover_Wheel_L/R/...       바퀴 메시 규격(축 Z, 반지름 100, 폭 100)
//   Rover_Fender_FL..RR.fbx -> FBX/Rover_Fender_FL..RR/...   원점 = 그 바퀴의 중심
//   휠캡: L 메시는 +Z, R 메시는 -Z. Roll 90°가 +Z를 -Y(왼쪽)로 보내므로 L을 왼쪽, R을 오른쪽 바퀴에 쓴다.
//
// 펜더는 차체에 붙어 있으면 서스펜션이 올라갈 때 타이어가 뚫고 나온다 (원본 모델에 여유가 거의 없다).
// 그래서 바퀴마다 FenderMount를 두고, 바퀴의 서스펜션 위치와 조향(Yaw)만 따라가게 한다 (구르는 회전은 따르지 않는다).
// 임포트 전이면 바퀴는 엔진 Cylinder로, 차체와 펜더는 빈 채로 둔다 (물리는 그대로 동작한다).
UCLASS()
class ARover : public AWheeledVehicle
{
	GENERATED_BODY()
public:
	ARover();

protected:
	virtual void BeginPlay() override;
	virtual void UpdateWheelVisuals() override;

private:
	USkeletalMeshComponent* DriverMesh = nullptr;
	USceneComponent* FenderMounts[NumWheels] = {};
	UStaticMeshComponent* Fenders[NumWheels] = {};
};
