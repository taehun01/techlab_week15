#pragma once

#include "GameFramework/Actor.h"
#include "PortalActor.generated.h"

class FSceneRenderer;
class UCameraComponent;
class UStaticMeshComponent;
struct FSceneRenderData;
struct FSceneViewTargets;

UCLASS()
class APortalActor : public AActor
{
	GENERATED_BODY()

public:
	APortalActor();
	~APortalActor() override;
	using Super::Serialize;
	void Serialize(FStructuredArchive::FRecord Record) override;

	// 같은 레벨의 출구 위치와 안쪽 방향을 지정하는 카메라 액터 이름.
	UPROPERTY(EditAnywhere)
	FName DestinationCameraName;

private:
	friend class FSceneRenderer;

	const UCameraComponent* FindDestinationCamera() const;

	UStaticMeshComponent* Frame = nullptr;
	TUniquePtr<FSceneViewTargets> CaptureTargets;
	TUniquePtr<FSceneRenderData> CaptureRenderData;
};
