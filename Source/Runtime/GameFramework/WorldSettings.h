#pragma once

#include "GameFramework/Actor.h"
#include "GameFramework/GameModeBase.h"
#include "UObject/SubclassOf.h"
#include "WorldSettings.generated.h"

// 레벨마다 하나씩 두고 씬에 저장하는 설정 액터
UCLASS()
class AWorldSettings : public AActor
{
	GENERATED_BODY()

public:
	AWorldSettings();

	// 이 레벨에서 쓸 GameMode 오버라이드. None이면 프로젝트 기본 GameMode를 사용한다.
	UPROPERTY(EditAnywhere)
	TSubclassOf<AGameModeBase> DefaultGameMode;

	// UE AWorldSettings::bGlobalGravitySet / GlobalGravityZ. 켜면 이 레벨의 중력을 GlobalGravityZ(cm/s², 아래가 -)로 바꾼다.
	// 끄면 엔진 기본 중력(-WorldGravity = -980)을 쓴다. 물리 씬(강체·차량)과 이동 컴포넌트가 따른다.
	UPROPERTY(EditAnywhere)
	bool bGlobalGravitySet = false;
	UPROPERTY(EditAnywhere)
	float GlobalGravityZ = -980.0f;
};
