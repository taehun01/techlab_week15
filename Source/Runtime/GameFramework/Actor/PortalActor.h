#pragma once

#include "GameFramework/Actor.h"
#include "Math/Transform.h"
#include "PortalActor.generated.h"

class FSceneRenderer;
class APlayerController;
class UCameraComponent;
class UStaticMeshComponent;
class UStaticMesh;
struct FSceneRenderData;
struct FSceneViewTargets;

UCLASS()
class APortalActor : public AActor
{
	GENERATED_BODY()

public:
	APortalActor();
	~APortalActor() override;
	void EndPlay() override;
	using Super::Serialize;
	void Serialize(FStructuredArchive::FRecord Record) override;
	static bool TryTeleportPlayer(APlayerController& Controller);

	const UStaticMeshComponent* GetPhotoCutSource() const;
	UStaticMeshComponent* StagePhotoCut(UStaticMesh& Mesh);
	void CommitPhotoCut(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Mesh);
	void UndoPhotoCut();
	void DiscardOldestPhotoCut();
	bool IsOperational() const { return !bPhotoCut; }

	UPROPERTY(EditAnywhere)
	bool bPhotoCutTarget = false;

	// 같은 레벨에서 출구 창의 중심과 전방을 지정하는 카메라 액터 이름.
	UPROPERTY(EditAnywhere)
	FName DestinationCameraName;

private:
	friend class FSceneRenderer;
	friend class APlayerController;

	const UCameraComponent* FindDestinationCamera() const;
	FMatrix GetEntryToExitTransform(const FVector& ViewLocation, const UCameraComponent& Exit) const;
	bool BeginTeleport(APlayerController& Controller, const FMinimalViewInfo& PlayerView, const UCameraComponent& Exit);
	bool UpdateTeleport(APlayerController& Controller, float DeltaTime);
	float GetWindowExpansion() const;
	FTransform GetPawnPose(const FTransform& ViewPose) const;
	FTransform GetExitView(const UCameraComponent& Exit) const;

	struct FPhotoCutState;
	TArray<TUniquePtr<FPhotoCutState>> PhotoCutHistory;
	TUniquePtr<UStaticMesh> CutFrameMesh;
	UStaticMeshComponent* CutFrame = nullptr;
	bool bPhotoCut = false;
	UStaticMeshComponent* Frame = nullptr;
	TUniquePtr<FSceneViewTargets> CaptureTargets;
	TUniquePtr<FSceneRenderData> CaptureRenderData;
	FTransform StartView;
	FTransform ApproachView;
	FTransform CrossingView;
	FMatrix ViewToPawnRotation = FMatrix::Identity;
	FVector LocalCameraOffset = FVector::ZeroVector;
	float TransitionElapsed = 0.0f;
	bool bUsesControlRotation = false;
};

