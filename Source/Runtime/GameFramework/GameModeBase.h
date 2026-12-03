#pragma once

#include "GameFramework/Actor.h"
#include "UObject/SubclassOf.h"
#include "GameModeBase.generated.h"

class APawn;
class APlayerController;
class APlayerStart;

// 게임 규칙과 기본 Pawn을 정한다. 플레이할 때마다 새로 만들고 씬에는 저장하지 않는다.
UCLASS()
class AGameModeBase : public AActor
{
	GENERATED_BODY()

public:
	AGameModeBase();

	// 플레이어 컨트롤러를 새로 Spawn하고 반환한다.
	virtual APlayerController* SpawnPlayerController();

	// 주어진 태그로 PlayerStart를 찾는다. 일치하는 태그가 없으면 태그가 없는 PlayerStart 중 첫번째를, 그래도 없으면 그냥 첫 PlayerStart를, 아예 없으면 nullptr 반환
	virtual APlayerStart* FindPlayerStart(FName IncomingTag) const;

	// StartSpot의 위치와 Yaw로 기본 Pawn을 만든다. StartSpot이 없으면 월드 원점을 쓴다.
	virtual APawn* SpawnDefaultPawnFor(const AActor* StartSpot);

	// 기본 Pawn을 지정한 위치에 만든다. 빙의는 UWorld::BeginPlay에서 한다.
	virtual APawn* SpawnDefaultPawnAtTransform(const FTransform& SpawnTransform);

protected:
	// 블루프린트가 없으므로 자식 클래스의 생성자에서 정한다.
	TSubclassOf<APawn> DefaultPawnClass;
	TSubclassOf<APlayerController> PlayerControllerClass;
};