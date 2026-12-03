#include "EnginePCH.h"
#include "Gameplay/EarthGameMode.h"

#include "Gameplay/KurisuCharacter.h"

APawn* AEarthGameMode::SpawnDefaultPawnAtTransform(const FTransform& SpawnTransform)
{
	APawn* Pawn = Super::SpawnDefaultPawnAtTransform(SpawnTransform);

	if (AKurisuCharacter* Kurisu = Cast<AKurisuCharacter>(Pawn))
	{
		constexpr float SpeedMultiplier = 2.0f;
		Kurisu->WalkSpeed *= SpeedMultiplier;
		Kurisu->RunSpeed *= SpeedMultiplier;
	}

	return Pawn;
}
