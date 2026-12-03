#pragma once

#include "Gameplay/KurisuGameMode.h"
#include "EarthGameMode.generated.h"

UCLASS()
class AEarthGameMode : public AKurisuGameMode
{
	GENERATED_BODY()

public:
	APawn* SpawnDefaultPawnAtTransform(const FTransform& SpawnTransform) override;
};
