#pragma once

#include "GameFramework/Actor.h"
#include "PlayerStart.generated.h"

class UBillboardComponent;
class UCapsuleComponent;
class UStaticMeshComponent;

// GameMode가 Pawn을 생성할 위치와 방향. 액터의 위치는 캡슐 중심이고, +X가 앞이다.
UCLASS()
class APlayerStart : public AActor
{
	GENERATED_BODY()

public:
	APlayerStart();

	// 레벨을 이동할 때 도착 지점을 고르는 태그. None이면 기본 시작 지점으로 먼저 쓴다.
	UPROPERTY(EditAnywhere)
	FName PlayerStartTag;

private:
	UCapsuleComponent* CapsuleComponent = nullptr;
	UStaticMeshComponent* ArrowComponent = nullptr;
	UBillboardComponent* BillboardComponent = nullptr;
};