#pragma once

#include "GameFramework/Actor.h"
#include "LevelTransitionTrigger.generated.h"

class UBoxComponent;
class UPrimitiveComponent;
class UStaticMeshComponent;

// 플레이어가 들어오면 다른 레벨로 이동시킨다.
UCLASS()
class ALevelTransitionTrigger : public AActor
{
	GENERATED_BODY()

public:
	ALevelTransitionTrigger();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	// 이동할 맵. OpenLevel에 넘기는 이름과 같다. (예: MapB)
	UPROPERTY(EditAnywhere)
	FString TargetLevel;

	// 새 맵에서 도착할 PlayerStart의 태그. None이면 기본 시작 지점을 쓴다.
	UPROPERTY(EditAnywhere)
	FName TargetPlayerStartTag;

private:
	void HandleBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp);

	UBoxComponent* BoxComponent = nullptr;
	UStaticMeshComponent* IconComponent = nullptr;

	// 첫 Tick 뒤에 처음 겹친 액터를 검사하므로, 두 번째 Tick부터 이동을 허용한다.
	bool bHasTicked = false;
	bool bIsArmed = false;
};