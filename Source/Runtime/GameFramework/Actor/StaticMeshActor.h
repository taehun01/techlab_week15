#pragma once

#include "GameFramework/Actor.h"
#include "Components/StaticMeshComponent.h"
#include "StaticMeshActor.generated.h"

UCLASS()
class AStaticMeshActor : public AActor
{
	GENERATED_BODY()
public:
	AStaticMeshActor();
	virtual ~AStaticMeshActor() = default;

	virtual void BeginPlay() override;

	UStaticMeshComponent* GetStaticMeshComponent() const { return StaticMeshComponent; }
	void SetPrimitiveType(EPrimitiveType Type);

	// true면 사진 촬영/스튜디오 캡처 시 프러스텀 내부에 있으면 3D 액터로 함께 복제된다
	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = false;

private:
	UStaticMeshComponent* StaticMeshComponent;
};
