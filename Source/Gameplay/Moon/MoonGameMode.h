#pragma once

#include "GameFramework/GameModeBase.h"
#include "MoonGameMode.generated.h"

// Moon 레벨의 GameMode. 플레이어는 월면차(ARover)로 시작한다.
// PlayerStart(이동할 때 받은 태그, 예: FromEarth)에 로버를 만들고 AMoonPlayerController가 조종한다.
UCLASS()
class AMoonGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AMoonGameMode();
};
