#pragma once

#include "GameFramework/Actor.h"
#include "Math/Frustum.h"
#include "Math/Transform.h"
#include "Render/RenderEnums.h"
#include "PortalActor.generated.h"

class FSceneRenderer;
class APlayerController;
class UCameraComponent;
class UParticleSystemComponent;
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
	void PostConstruct() override;
	void BeginPlay() override;
	void EndPlay() override;
	using Super::Serialize;
	void Serialize(FStructuredArchive::FRecord Record) override;
	void PostEditChangeProperty(const FProperty& Property) override;
	static bool TryTeleportPlayer(APlayerController& Controller);
	static APortalActor* FindNearbyPortal(APlayerController& Controller);
	static bool ConsumeArrivedByPortal();

	const UStaticMeshComponent* GetPhotoCutSource() const;
	UStaticMeshComponent* StagePhotoCut(UStaticMesh& Mesh);
	void CommitPhotoCut(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Mesh, const FFrustumPlanes& WindowCut);
	void UndoPhotoCut();
	void DiscardOldestPhotoCut();
	bool IsPowered() const;
	void SetPowerSourceState(const FString& SourceName, bool bPowered);
	int32 GetActivePowerCount() const { return ActivePowerSources.Num(); }
	void ApplyFrameStyle();
	bool IsOperational() const { return !bPhotoCut && IsPowered(); }
	const UStaticMeshComponent* GetVisualFrame() const;
	bool IsVisualShown(bool bGameView) const;
	FMatrix GetWindowWorldMatrix() const;
	float GetWindowRadius() const;

	UPROPERTY(EditAnywhere)
	bool bUseTeleporterMesh = true;

	UPROPERTY(EditAnywhere)
	bool bPhotoCutTarget = true;

	UPROPERTY(EditAnywhere)
	bool bPhotoCaptureTarget = false;

	// 같은 레벨에서 출구 창의 중심과 전방을 지정하는 카메라 액터 이름.
	UPROPERTY(EditAnywhere)
	FName DestinationCameraName;

	// 비어 있지 않으면 원형 창 확장이 끝난 직후 해당 맵으로 레벨 전환한다.
	UPROPERTY(EditAnywhere)
	FString NextMapPath;

	UPROPERTY(EditAnywhere)
	bool bRequiresPower = false;

	UPROPERTY(EditAnywhere)
	int32 RequiredPowerSources = 1;

	UPROPERTY(EditAnywhere)
	bool bGrayscaleFrame = false;

	UPROPERTY(EditAnywhere)
	bool bShowLockScreen = false;

private:
	friend class FSceneRenderer;
	friend class APlayerController;

	bool UsesGrayscaleWindow(const UStaticMeshComponent& VisualFrame) const;
	const UCameraComponent* FindDestinationCamera() const;
	FMatrix GetEntryToExitTransform(const FVector& ViewLocation, const UCameraComponent& Exit) const;
	bool BeginTeleport(APlayerController& Controller, const FMinimalViewInfo& PlayerView, const UCameraComponent& Exit);
	bool UpdateTeleport(APlayerController& Controller, float DeltaTime);
	float GetApproachAlpha() const;
	float GetWindowExpansion() const;
	FTransform GetPawnPose(const FTransform& ViewPose) const;
	FTransform GetExitView(const UCameraComponent& Exit) const;

	EMaterialRenderStyle ResolveParticleRenderStyle() const;
	void SyncParticleRenderStyle();
	void UpdateDamagedParticles();
	void UpdateActiveParticles();

	struct FPhotoCutState;
	TArray<TUniquePtr<FPhotoCutState>> PhotoCutHistory;
	TArray<FFrustumPlanes> PhotoWindowCuts;
	TUniquePtr<UStaticMesh> CutFrameMesh;
	UStaticMeshComponent* CutFrame = nullptr;
	bool bPhotoCut = false;
	UStaticMeshComponent* Frame = nullptr;
	UStaticMeshComponent* TeleporterMesh = nullptr;
	UParticleSystemComponent* DamagedParticles = nullptr;
	UParticleSystemComponent* ActiveParticles = nullptr;
	TUniquePtr<FSceneViewTargets> CaptureTargets;
	TUniquePtr<FSceneRenderData> CaptureRenderData;
	bool bArrivalPreviewAttempted = false;
	FTransform StartView;
	FTransform ApproachView;
	FTransform CrossingView;
	FMatrix ViewToPawnRotation = FMatrix::Identity;
	FVector LocalCameraOffset = FVector::ZeroVector;
	float TransitionElapsed = 0.0f;
	bool bUsesControlRotation = false;
	TArray<FString> ActivePowerSources;
};

