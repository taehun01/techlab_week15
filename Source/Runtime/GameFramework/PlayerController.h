#pragma once

#include "Render/RenderEnums.h"

#include "GameFramework/Actor.h"
#include "Input/InputSystem.h"
#include "Core/Misc/Optional.h"
#include "Math/Vector2.h"
#include "Components/PathFollowingComponent.h"
#include "Navigation/NavigationTypes.h"
#include "UObject/WeakObjectPtr.h"
#include "PlayerController.generated.h"

class APawn;
class APlayerCameraManager;
class APortalActor;
class FSceneRenderer;
class UCurveFloat;
struct FVector2;

UCLASS()
class APlayerController : public AActor
{
	GENERATED_BODY()
public:
	APlayerController();
	void Tick(float DeltaTime) override;
	virtual void ProcessPlayerInput(float DeltaTime);
	void Possess(APawn* InPawn);
	void UnPossess();
	APawn* GetPawn() const { return PossessedPawn; }
	// GoalExtent를 주면 목표점을 그 범위 안의 가장 가까운 내비메시 지점으로 옮긴다. 없으면 에이전트 기본 범위.
	FNavigationPathResult MoveToLocation(const FVector& Goal, float AcceptanceRadius = 12.0f,
		const FNavQueryExtent* GoalExtent = nullptr);
	bool RequestFollowPath(const TArray<FVector>& WorldPath, float AcceptanceRadius, bool bPartial = false);
	void StopFollowingPath();
	bool IsFollowingPath() const { return PathFollowingComponent->IsFollowing(); }
	ENavigationPathFollowStatus GetPathFollowStatus() const { return PathFollowingComponent->GetStatus(); }
	// UI를 통과한 클릭 눌림은 뷰포트 내부 좌표를 함께 전달
	virtual void InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition = nullptr);
	bool IsKeyDown(int32 Key) const { return Key >= 0 && Key < 256 && bKeyDown[Key]; }
	virtual void InputAxis(EGameInputAxis Axis, float Delta);
	virtual void ClearInputState();
	bool IsPortalTransitionActive() const;

	// UE APlayerController와 같다: true를 넘길 때마다 쌓이고 false로 하나씩 푼다. 쌓여 있으면 WASD 이동 입력을 Pawn에 넘기지 않는다.
	// (카운트다운처럼 게임 규칙이 잠시 조작을 막을 때 쓴다. 키 상태 자체는 계속 갱신된다.)
	void SetIgnoreMoveInput(bool bNewMoveInput);
	void ResetIgnoreMoveInput() { IgnoreMoveInput = 0; }
	bool IsMoveInputIgnored() const { return IgnoreMoveInput > 0; }

	FRotator ControlRotation;
	// PCM을 만들고 주인을 알려준다.
	void SpawnPlayerCameraManager();
	// Wolrd Tick으로부터 전달
	void UpdateCameraManager(float DeltaTime);
	APlayerCameraManager* GetCameraManager() const { return PlayerCameraManager; }
	// 3D 사운드의 리스너 위치와 방향 (UE APlayerController::GetAudioListenerPosition).
	// 카메라 매니저의 최종 시점을 쓰고, 없으면 조종 중인 Pawn, 둘 다 없으면 원점을 돌려준다.
	void GetAudioListenerPosition(FVector& OutLocation, FVector& OutFrontDir, FVector& OutRightDir) const;

	// 새 입력 프레임과 포커스 상실 때 일회성 입력 정리 (파생 클래스는 Super를 부른다)
	virtual void ResetFrameInput();
	virtual void GetRewindVisualParams(float& OutStrength, float& OutTimeSeconds, float& OutBandPhase)
	{
		OutStrength = 0.0f;
		OutTimeSeconds = 0.0f;
		OutBandPhase = 0.0f;
	}
	// 촬영 프레임에서 사용할 필터와 필름 종횡비를 돌려준다.
	virtual EMaterialRenderStyle GetPhotoViewFilter(float&) const { return EMaterialRenderStyle::Default; }

	// 월드 클릭: 켜 두면 우클릭 좌표를 받아 두었다가 스크립트가 한 번 꺼내 간다 (UE APlayerController의 bEnableClickEvents)
	void SetWorldClickEnabled(bool bEnabled);
	bool IsWorldClickEnabled() const { return bWorldClickEnabled; }
	TOptional<FVector2> ConsumeCursorClick();

	// 이번 프레임에 굴린 휠 칸 수(위로 +, 아래로 -)를 꺼내고 비운다. 보기 입력 차단과 무관하게 받는다.
	float ConsumeMouseWheel();

	// 게임이 마우스를 사용하는 동안의 커서 표시 요청
	void SetShowMouseCursor(bool bVisible){ ShowMouseCursorOverride.Emplace(bVisible); }

	// 명시적인 요청이 없는 씬에서는 실행 환경의 기본 표시값 사용
	bool ShouldShowMouseCursor(bool bDefaultVisible) const{ return ShowMouseCursorOverride.Get(bDefaultVisible); }

	// 마우스 회전 입력에 대한 차단 요청을 추가하거나 해제
	void SetIgnoreLookInput(bool bIgnore);

	// 시네마틱 연출 중 이동/시점 입력 차단 및 입력 상태 정리
	virtual void SetCinematicMode(bool bEnable);
	bool IsCinematicMode() const { return bCinematicMode; }
	void SetControlRotation(const FRotator& NewRotation);

protected:
	// 순간이동이 승인되면 게임별 진입 연출을 시작한다.
	virtual void OnPortalEntered() {}
	// 원형 창이 확대되기 시작하면 게임별 연출을 시작한다.
	virtual void OnPortalExpansionStarted() {}

private:
	friend class APortalActor;
	friend class FSceneRenderer;

	APlayerCameraManager* PlayerCameraManager = nullptr;
	APawn* PossessedPawn = nullptr;
	TWeakObjectPtr<APortalActor> ActivePortal;
	UPathFollowingComponent* PathFollowingComponent = nullptr;
	bool bKeyDown[256]{};
	bool bPortalConsumedUpKey = false;
	TOptional<bool> ShowMouseCursorOverride;
	int32 IgnoreLookInput = 0;
	bool bCinematicMode = false;
	// 씬이 명시적으로 요청한 경우에만 클릭을 월드 피킹에 배정
	bool bWorldClickEnabled = false;
	// 피킹용으로 받아 두고 스크립트가 아직 읽지 않은 클릭 좌표
	TOptional<FVector2> PendingCursorClick;
	// 스크립트가 아직 읽지 않은 이번 프레임 휠 값 (Win32 단위, 한 칸 = 120)
	float PendingMouseWheel = 0.0f;
protected:
	// 파생 컨트롤러가 다른 용도(카메라 모드 등)로 우클릭을 쓰는 동안 false를 돌려 월드 클릭을 막는다.
	virtual bool CanAcceptWorldClick() const { return true; }

	float MouseAxisX = 0.0f;
	float MouseAxisY = 0.0f;
	float LookSensitivity = 0.1f;
	uint8 IgnoreMoveInput = 0;
};
