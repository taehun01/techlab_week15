#pragma once

#include "GameFramework/Actor.h"
#include "Components/BillboardComponent.h"
#include "Components/SkySphereComponent.h"
#include "SkySphereActor.generated.h"

UCLASS()
class ASkySphereActor final : public AActor
{
	GENERATED_BODY()

public:
	ASkySphereActor();
	virtual ~ASkySphereActor() override = default;

	ASkySphereActor(const ASkySphereActor&) = delete;
	ASkySphereActor operator=(const ASkySphereActor&) = delete;

	UBillboardComponent* GetBillboardComponent() const { return BillboardComponent; }
	USkySphereComponent* GetSkySphereComponent() const { return SkySphereComponent; }

private:
	USkySphereComponent* SkySphereComponent = nullptr;
	UBillboardComponent* BillboardComponent = nullptr;
};
