#pragma once

#include "GameFramework/Actor.h"
#include "CameraModifier_CameraShake.h"
#include "Render/PostProcess/PostProcessSettings.h"
#include "UObject/WeakObjectPtr.h"
#include "PlayerCameraManager.generated.h"

struct FMinimalViewInfo
{
	FVector Location;
	FRotator Rotation;
	float FOV = 60.0f;
	float AspectRatio = 16.0f / 9.0f;
	float OrthoWidth = 1600.0f;
	float NearClip = 10.0f;
	float FarClip = 1000000.0f;
	bool bIsOrthogonal = false;

	FPostProcessSettings PostProcessSettings;
	float PostProcessBlendWeight = 1.0f;

	void BlendViewInfo(const FMinimalViewInfo& Other, float Alpha);
	FMatrix CalculateViewMatrix() const;
	FMatrix CalculateProjectionMatrix() const;
};

struct FViewTarget
{
	// 대상 액터는 언제든 파괴될 수 있으므로 약하게 가리킨다 (UE도 FTViewTarget::Target을 약하게 확인한다).
	TWeakObjectPtr<AActor> Target;
	FMinimalViewInfo POV;

	void SetTarget(AActor* InTarget) { Target = InTarget; }
	// 대상을 정한 적이 있는지 (파괴됐어도 true). 파괴된 대상은 CheckViewTarget이 대체한다.
	bool HasTarget() const { return !Target.IsExplicitlyNull(); }
};

enum class EViewTargetBlendFunction : uint8
{
	Linear,  // alpha = t
	Cubic,   // alpha = 3t^2 - 2t^3
	EaseIn,  // alpha = t^e
	EaseOut, // 1- (1-t)^e
	EaseInOut,
	SmoothStep,
};

struct FViewTargetTransitionParams
{
	float BlendTime = 0.0f;
	float BlendExp = 2.0f;
	EViewTargetBlendFunction BlendFunction = EViewTargetBlendFunction::Cubic;
	bool bLockOutgoing = false;
	float GetBlendAlpha(float TimePct) const;
};
class UCameraModifier;
class APlayerController;

UCLASS()
class APlayerCameraManager : public AActor
{
	GENERATED_BODY()
public:
	APlayerCameraManager() {};
	~APlayerCameraManager() override;

	void AddCameraModifier(UCameraModifier* Modifier);
	void RemoveCameraModifier(UCameraModifier* Modifier);
	UCameraModifier* FindCameraModifierByClass(UClass* ModifierClass) const;

	const FViewTarget& GetViewTarget() const { return ViewTarget; }
	const FMinimalViewInfo& GetCameraCachePOV() const { return CameraCachePOV; }

	bool HasCameraCache() const { return bCameraCacheValid; }
	bool IsBlending() const { return PendingViewTarget.HasTarget(); }
	// 이 액터의 눈으로 카메라를 보겠다.
	void SetViewTarget(AActor* NewTarget, const FViewTargetTransitionParams& Params = {});
	void UpdateViewTarget(FViewTarget& OutVT, float DeltaTime);
	void UpdateCamera(float DeltaTime);
	void InitializeFor(APlayerController* PC);
	void CheckViewTarget(FViewTarget& VT);
	void ApplyCameraModifiers(float DeltaTime, FMinimalViewInfo& InOutPOV);

	APlayerController* GetOwningPlayerController() const { return PlayerControllerOwner; }

	void StartCameraFade(float FromAlpha, float ToAlpha, float Duration, FLinearColor Color, bool bHoldWhenFinished);
	void UpdateFade(float DeltaTime);
	void StopCameraFade();

	UCameraShakeBase* StartCameraShake(UClass* ShakeClass, float Scale = 1.0f);
	void StopCameraShake(UCameraShakeBase* ShakeInstance, bool bImmediately = false);
	void StopAllCameraShakes(bool bImmediately = false);

	void SetLetterbox(float TargetAspect, float BlendTime);
	void UpdateLetterbox(float DeltaTime);

public:
	FLinearColor FadeColor{0, 0, 0, 1}; // 지금은 초기값이 없음
	float FadeAmount = 0.0f;
	bool bEnableFading = false; // UE APlayerCameraManager::bEnableFading
	float LetterboxAmount = 0.0f;
	float LetterboxAspect = 2.39f;
	float LetterboxTarget = 0.0f;     // 추가
	float LetterboxBlendSpeed = 0.0f; // 추가
	float VignetteIntensity = 0.0f;

	FVector2 FadeAlpha;
	float FadeTime;
	float FadeTimeRemaining;
	bool bHoldFadeWhenFinished;
	bool bAutoAnimateFade; // false = SetManualCameraFade로 FadeAmount 직접 지정

	FName CameraStyle;
	FViewTarget ViewTarget;

protected:
	TArray<UCameraModifier*> ModifierList;
	APlayerController* PlayerControllerOwner = nullptr;
	FMinimalViewInfo CameraCachePOV;
	bool bCameraCacheValid = false;

	FViewTarget PendingViewTarget;
	FViewTargetTransitionParams BlendParams;
	float BlendTimeToGo = 0.0f;
	bool bFreezeOutgoing = false;
};
