#include "EnginePCH.h"
#include "Gameplay/KurisuGameMode.h"

#include "Gameplay/KurisuCharacter.h"
#include "Gameplay/MyPlayerController.h"

AKurisuGameMode::AKurisuGameMode()
{
	DefaultPawnClass = AKurisuCharacter::StaticClass();
	PlayerControllerClass = AMyPlayerController::StaticClass();
}