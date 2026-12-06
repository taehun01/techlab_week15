#pragma once

#include "Components/ActorComponent.h"
#include "PathFollowingComponent.generated.h"

enum class ENavigationPathFollowStatus : uint8
{
	Idle,
	Following,
	Reached,
	Blocked,
	ReachedPartialEnd,
};

// 한 층의 보행 경로를 따라갈 수평 입력 방향을 계산한다.
UCLASS()
class UPathFollowingComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	bool SetPath(const TArray<FVector>& WorldPath, float InAcceptanceRadius,
		bool bPartial = false, float InVerticalAcceptance = 150.0f);
	void Reset();
	bool IsFollowing() const { return Status == ENavigationPathFollowStatus::Following; }
	ENavigationPathFollowStatus GetStatus() const { return Status; }
	bool GetCurrentWaypoint(FVector& OutWaypoint) const;
	const TArray<FVector>& GetPathPoints() const { return PathPoints; }
	int32 GetCurrentPointIndex() const { return CurrentPointIndex; }

	FVector Update(const FVector& CurrentLocation, float DeltaTime);

private:
	TArray<FVector> PathPoints;
	int32 CurrentPointIndex = 0;
	float AcceptanceRadiusSquared = 0.0f;
	float VerticalAcceptance = 150.0f;
	float ProgressReferenceDistance = -1.0f;
	float TimeWithoutProgress = 0.0f;
	bool bFollowingPartialPath = false;
	ENavigationPathFollowStatus Status = ENavigationPathFollowStatus::Idle;
};
