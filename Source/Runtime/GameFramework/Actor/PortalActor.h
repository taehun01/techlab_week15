#pragma once

#include "GameFramework/Actor.h"
#include "PortalActor.generated.h"

class FSceneRenderer;
class APlayerController;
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
	static bool TryTeleportPlayer(APlayerController& Controller);

	// 같은 레벨의 출구 기준과 도착 시점을 지정하는 카메라 액터 이름.
	UPROPERTY(EditAnywhere)
	FName DestinationCameraName;

private:
	friend class FSceneRenderer;

	const UCameraComponent* FindDestinationCamera() const;

	UStaticMeshComponent* Frame = nullptr;
	TUniquePtr<FSceneViewTargets> CaptureTargets;
	TUniquePtr<FSceneRenderData> CaptureRenderData;
};

