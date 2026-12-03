#pragma once

#include "Engine/ViewportClient.h"
#include "Math/Vector.h"
#include "Math/Vector2.h"
#include "Math/Rotator.h"
#include "Math/Matrix.h"
#include "Render/SceneView.h"
#include "Render/SceneRenderData.h"
#include "Render/SceneViewTargets.h"
#include "Render/SceneRenderOptions.h"
#include "UI/UIDrawList.h"

#include <functional>
#include "UObject/WeakObjectPtr.h"

class UWorld;
class UUserWidget;
class UWidget;
class UGameInstance;
class UEngine;
class UCameraComponent;
class FRenderer;
class FUIRenderer;

struct FWorldContext;
struct FSceneOverlayCallbacks;

// 게임 화면 위에 디버그 요소를 더 그리려는 쪽이 등록하는 함수. 씬 위에 그릴 일을 Overlays에 채운다.
// UE의 FDebugDrawDelegate에 해당한다. UE는 UDebugDrawService에 등록하고 UGameViewportClient::Draw가 부르지만,
// 이 엔진은 뷰포트 클라이언트가 하나를 직접 갖는다.
using FDebugDrawDelegate = std::function<void(const FSceneView&, FSceneOverlayCallbacks&)>;

// 게임 뷰포트의 마우스 캡처 정책
enum class EMouseCaptureMode : uint8
{
	NoCapture,										// 캡처하지 않음
	CapturePermanently,								// 캡처 유지
	CapturePermanently_IncludingInitialMouseDown,	// 캡처 유지 / 최초 클릭 플레이어에게 전달
	CaptureDuringMouseDown,							// 마우스 키다운 동안 캡처
	CaptureDuringRightMouseDown						// 우클릭 키다운 동안 캡처
};

// 게임 뷰포트 클라이언트 클래스
class FGameViewportClient : public FViewportClient
{
public:
	FGameViewportClient();
	virtual ~FGameViewportClient() override = default;

	// 월드 및 게임 인스턴스 초기화
	void Init(FWorldContext& InWorldContext, UEngine* InEngine);

	virtual UWorld* GetWorld() const override;

	virtual void MouseMove(FViewport* Viewport, int32 X, int32 Y) override;
	virtual bool InputKey(FViewport* Viewport, int32 Key, bool bDown) override;
	virtual bool InputAxis(FViewport* Viewport, int32 ControllerId, EGameInputAxis AxisKey, float Delta, float DeltaTime) override;

	bool SetMouseCaptureMode(EMouseCaptureMode InMode);
	// 현재 뷰포트 캡처 정책 조회
	EMouseCaptureMode GetMouseCaptureMode() const{ return MouseCaptureMode; }
	void ApplyMouseCursorVisibility(bool bVisible);

	// 게임 카메라 시점 계산
	FSceneView CalcSceneView(const FRect& InViewRect);

	// 이 뷰포트의 월드를 자기 카메라로 자기 타깃(ViewTargets)에 그린다. UE의 UGameViewportClient::Draw와 같은 자리다.
	// UE는 Draw(FViewport*, FCanvas*)이고, 이 엔진은 렌더러와 UI 렌더러를 인자로 받는다.
	// 무엇을 어떻게 보여 줄지는 EngineShowFlags에서 읽는다.
	// UIRenderer는 게임 UI를 그리는 데 쓴다. UE의 FCanvas에 해당하며 nullptr이면 UI를 그리지 않는다.
	// 씬을 그렸으면 true를 돌려준다.
	bool Draw(FRenderer* Renderer, FUIRenderer* UIRenderer);

	// 이 뷰포트가 무엇을 어떻게 보여 줄지 정하는 설정. Draw가 이 값으로 씬을 그린다.
	// UE의 UGameViewportClient::EngineShowFlags와 같은 자리이고 UE에서도 public 멤버다.
	// 게임 빌드는 UGameEngine이 게임 설정으로, PIE는 UEditorEngine이 에디터 설정으로 채운다.
	FSceneRenderOptions EngineShowFlags;

	// Draw가 패스를 등록할 때 부른다. 에디터가 PIE 화면에 충돌 도형, 기즈모 같은 것을 올릴 때 쓴다. 게임 빌드에서는 비어 있다.
	FDebugDrawDelegate DebugDrawDelegate;

	// 렌더 타깃 크기 관리
	virtual void Resize(FViewport* Viewport, uint32 NewWidth, uint32 NewHeight) override { Resize(NewWidth, NewHeight); }
	void Resize(uint32 InWidth, uint32 InHeight);

	const FRect& GetRect() const { return Rect; }
	void SetRect(const FRect& InRect) { Rect = InRect; }
	uint32 GetWidth() const { return Width; }
	uint32 GetHeight() const { return Height; }
	class FTexture2D* GetColorTarget() const { return ViewTargets.GetFrontSceneColor(); }
	class FTexture2D* GetDepthTarget() const { return ViewTargets.Depth.get(); }
	FSceneRenderData& GetRenderData() { return RenderData; }
	FSceneViewTargets& GetViewTargets() { return ViewTargets; }
	const FSceneViewTargets& GetViewTargets() const { return ViewTargets; }

	void SetGameInstance(UGameInstance* InGameInstance) { GameInstance = InGameInstance; }
	UGameInstance* GetGameInstance() const { return GameInstance; }

	void SetWorld(UWorld* InWorld);

	void SetCameraComponent(UCameraComponent* InCameraComponent);
	// 이 뷰포트가 실제로 그리고 마우스 Ray를 만드는 카메라. 첫 CalcSceneView 전에는 null일 수 있다.
	UCameraComponent* GetCameraComponent() const { return CameraComponent.Get(); }

	void Reset();

	virtual void LostFocus() override;

	// 화면에 올라간 UI
	void AddViewportWidget(UUserWidget* Widget);
	void RemoveViewportWidget(UUserWidget* Widget);
	void ClearViewportWidgets();
	void TickUI(float DeltaTime);
	// 화면 크기로 배치하고 DrawList를 채운다 (GameUI 오버레이 패스에서 호출)
	void PaintUI(FUIDrawList& DrawList);

	static constexpr float UIDesignHeight = 1080.0f;

	bool ScreenToWorldRay(float X, float Y, FRay* OutRay);
	// 월드 위치를 마지막으로 그린 뷰로 투영해 HUD 좌표(왼쪽 위 원점, 화면 높이 1080 기준 단위)로 돌려준다.
	// 카메라 뒤에 있으면 false. 머리 위 체력바처럼 월드 위치를 따라가는 위젯에 쓴다.
	bool WorldToHUD(const FVector& WorldPosition, FVector2* OutPosition) const;

protected:
	virtual bool HandleUIKey(int32 Key, bool bDown);
	virtual bool HandleUIAxis(EGameInputAxis AxisKey, float Delta);
	virtual bool HandleUIMouseMove(int32 X, int32 Y);

private:
	UCameraComponent* FindPlayerCamera() const;
	UWidget* HitTestUI(float X, float Y) const;

	// 직전 MouseMove의 타깃 픽셀을 표시 뷰포트 내부 좌표로 환산
	bool TryGetViewportMousePosition(FVector2& OutPosition) const;

	TArray<UUserWidget*> ViewportWidgets; // ZOrder 오름차순
	UWidget* HoveredWidget = nullptr;
	UWidget* PressedWidget = nullptr;
	int32 UIMouseX = 0;
	int32 UIMouseY = 0;

	UWorld* World = nullptr;
	UGameInstance* GameInstance = nullptr;
	UEngine* Engine = nullptr;
	// 플레이어 Pawn의 카메라일 수 있어 Pawn이 파괴되면 사라진다. 약하게 들고, 사라지면 다시 찾는다.
	TWeakObjectPtr<UCameraComponent> CameraComponent;

	EMouseCaptureMode MouseCaptureMode = EMouseCaptureMode::NoCapture;
	bool bMouseCursorHidden = false;

	// 마지막 성공 렌더의 행렬, 카메라 위치, 투영 모드
	// 폭과 높이가 0이면 역투영에 사용할 뷰가 없는 상태
	FViewContext LastRenderedView{};

	// 렌더 타깃 버퍼
	FRect Rect{};
	uint32 Width = 0;
	uint32 Height = 0;
	FSceneViewTargets ViewTargets;
	FSceneRenderData RenderData;
	// Draw가 게임 UI를 그릴 때 채우는 목록. 매 프레임 다시 채운다.
	FUIDrawList UIDrawList;
};
