#include "EnginePCH.h"
#include "Gameplay/Moon/MoonGameMode.h"

#include "Gameplay/Moon/MoonPlayerController.h"
#include "Gameplay/Vehicle/Rover.h"

AMoonGameMode::AMoonGameMode()
{
	DefaultPawnClass = ARover::StaticClass();
	PlayerControllerClass = AMoonPlayerController::StaticClass();
}
