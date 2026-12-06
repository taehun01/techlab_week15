#include "EnginePCH.h"
#include "Camera/CameraModifier_Photo.h"
#include "Engine/PhotoCapture.h"
#include "Render/PostProcess/ExposureMeterRenderer.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/DefaultPawn.h"
#include "GameFramework/PlayerController.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include <cmath>
#include "Math/Frustum.h"
#include "Render/RenderCommand.h"
#include "UI/UserWidget.h"
#include "UI/UIRenderer.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderer.h"

FGameViewportClient::FGameViewportClient()
{
}

void FGameViewportClient::Init(FWorldContext& InWorldContext, UEngine* InEngine)
{
	SetWorld(InWorldContext.World());
	GameInstance = InWorldContext.OwningGameInstance;
	Engine = InEngine;
}

UWorld* FGameViewportClient::GetWorld() const
{
	return World;
}

void FGameViewportClient::MouseMove(FViewport* Viewport, int32 X, int32 Y)
{
	HandleUIMouseMove(X, Y);
}

bool FGameViewportClient::TryGetViewportMousePosition(FVector2& OutPosition) const
{
	// 표시 영역과 렌더 타깃이 준비되고 커서가 화면 내부에 있는지 검사
	if (Rect.Width <= 0.0f || Rect.Height <= 0.0f || UIMouseX < 0 || UIMouseY < 0 ||
	    static_cast<uint32>(UIMouseX) >= Width || static_cast<uint32>(UIMouseY) >= Height)
		return false;
	// 렌더 타깃 픽셀을 표시 뷰포트의 왼쪽 위 기준 픽셀로 환산
	OutPosition.X = static_cast<float>(UIMouseX) * Rect.Width / static_cast<float>(Width);
	OutPosition.Y = static_cast<float>(UIMouseY) * Rect.Height / static_cast<float>(Height);
	return true;
}

bool FGameViewportClient::SetMouseCaptureMode(EMouseCaptureMode InMode)
{
	// 게임 빌드는 자유 커서 사용, 상시 캡처는 기존 PIE 경로에서 처리
	const bool bSupportsPermanentCapture = World && World->IsPlayInEditor();
	if (InMode != EMouseCaptureMode::NoCapture &&
	    (InMode != EMouseCaptureMode::CapturePermanently || !bSupportsPermanentCapture))
	{
		return false;
	}

	MouseCaptureMode = InMode;
	return true;
}

void FGameViewportClient::ApplyMouseCursorVisibility(bool bVisible)
{
	const bool bShouldHide = !bVisible;
	if (bMouseCursorHidden == bShouldHide)
		return;

	// Windows 표시 카운터가 누적되지 않도록 상태가 바뀔 때만 호출
	::ShowCursor(bVisible ? TRUE : FALSE);
	bMouseCursorHidden = bShouldHide;
}

bool FGameViewportClient::InputKey(FViewport* Viewport, int32 Key, bool bDown)
{
	if (HandleUIKey(Key, bDown))
		return true;

	APlayerController* PC = World ? World->GetPlayerController() : nullptr;
	if (!PC)
	{
		return false;
	}
	// 좌·우 버튼을 누른 순간의 표시 뷰포트 기준 좌표
	FVector2 MousePosition;
	const bool bRightButton = Key == static_cast<int32>(EKeyCode::RButton);
	const bool bMousePressed = bDown && (bRightButton || Key == static_cast<int32>(EKeyCode::LButton));

	// UI 위 우클릭은 키 상태만 전달하기 위한 좌표 제외
	const bool bHasPosition = bMousePressed && TryGetViewportMousePosition(MousePosition) &&
	    (!bRightButton ||!HitTestUI(static_cast<float>(UIMouseX), static_cast<float>(UIMouseY)));

	PC->InputKey(Key, bDown, bHasPosition ? &MousePosition : nullptr);
	return true;
}

bool FGameViewportClient::InputAxis(FViewport* Viewport, int32 ControllerId, EGameInputAxis AxisKey, float Delta, float DeltaTime)
{
	if (HandleUIAxis(AxisKey, Delta))
		return true;

	if (World)
	{
		if (APlayerController* PC = World->GetPlayerController())
		{
			PC->InputAxis(AxisKey, Delta);
			return true;
		}
	}
	return false;
}

void FGameViewportClient::LostFocus()
{
	// 게임 입력 영역을 떠날 때 이 뷰포트가 숨겼던 커서 복원
	ApplyMouseCursorVisibility(true);

	// 영역을 벗어난 뒤에도 버튼이 호버 상태로 남지 않도록 정리
	if (HoveredWidget)
	{
		UWidget* Widget = HoveredWidget;
		HoveredWidget = nullptr;
		Widget->OnMouseLeave();
	}

	// 화면 밖에서 버튼을 떼는 경우를 위해 UI 눌림 취소
	if (PressedWidget)
	{
		UWidget* Widget = PressedWidget;
		PressedWidget = nullptr;
		Widget->OnMouseButtonUp(false);
	}

	if (World)
	{
		if (APlayerController* PC = World->GetPlayerController())
			PC->ClearInputState();
	}
}

bool FGameViewportClient::WorldToHUD(const FVector& WorldPosition, FVector2* OutPosition) const
{
	const FViewContext& View = LastRenderedView;
	if (!OutPosition || View.Width == 0 || View.Height == 0 || Width == 0 || Height == 0)
		return false;

	// 엔진의 행 벡터 규약: 클립 = 위치 * ViewProjection
	const FVector4 Clip = FVector4(WorldPosition.X, WorldPosition.Y, WorldPosition.Z, 1.0f) * View.ViewProjection;
	if (!std::isfinite(Clip.W) || Clip.W <= 1.0e-4f)
		return false;

	const float NdcX = Clip.X / Clip.W;
	const float NdcY = Clip.Y / Clip.W;
	// PaintUI와 같은 배율 (화면 높이 / 1080)로 나눠 위젯 Offsets와 같은 단위로 맞춘다
	const float Scale = static_cast<float>(Height) / UIDesignHeight;
	OutPosition->X = (NdcX + 1.0f) * 0.5f * static_cast<float>(Width) / Scale;
	OutPosition->Y = (1.0f - NdcY) * 0.5f * static_cast<float>(Height) / Scale;
	return true;
}

bool FGameViewportClient::ScreenToWorldRay(float X, float Y, FRay* OutRay)
{
	const FRect& DisplayRect = GetRect();
	const FViewContext& View = LastRenderedView;

	// 그려진 뷰와 표시 영역 내부의 좌표가 준비된 경우에만 역투영
	if (!OutRay || View.Width == 0 || View.Height == 0 ||
	    DisplayRect.Width <= 0.0f || DisplayRect.Height <= 0.0f ||
	    X < 0.0f || Y < 0.0f || X >= DisplayRect.Width || Y >= DisplayRect.Height)
	{
		return false;
	}

	// 역행렬 존재 여부 확인
	const float Determinant = View.ViewProjection.Determinant();
	if (!std::isfinite(Determinant) || FMath::IsNearlyZero(Determinant))
	{
		return false;
	}

	// 표시 영역 내부 픽셀을 오른쪽 +X, 위쪽 +Y인 NDC로 변환
	const float NdcX = 2.0f * X / DisplayRect.Width - 1.0f;
	const float NdcY = 1.0f - 2.0f * Y / DisplayRect.Height;
	const FMatrix InvViewProjection = View.ViewProjection.Inverse();

	// 엔진의 행 벡터 규약으로 같은 픽셀의 근평면 점과 내부 깊이 점 복원
	// 방향에만 쓸 두 번째 점은 원평면 대신 깊이 0.5를 사용해 작은 W 회피
	const FVector4 NearH = FVector4(NdcX, NdcY, 0.0f, 1.0f) * InvViewProjection;
	const FVector4 MidH = FVector4(NdcX, NdcY, 0.5f, 1.0f) * InvViewProjection;
	if (!std::isfinite(NearH.W) || FMath::IsNearlyZero(NearH.W) ||
	    !std::isfinite(MidH.W) || FMath::IsNearlyZero(MidH.W))
	{
		return false;
	}

	const FVector NearPoint(NearH.X / NearH.W, NearH.Y / NearH.W, NearH.Z / NearH.W);
	const FVector MidPoint(MidH.X / MidH.W, MidH.Y / MidH.W, MidH.Z / MidH.W);

	// 원근은 카메라 위치, 직교는 클릭 위치의 근평면 점에서 레이 시작
	const FVector Origin = View.bOrthographic ? NearPoint : View.CameraPosition;
	const FVector Direction = MidPoint - Origin;
	const float LengthSquared = Direction.SizeSquared();
	if (!std::isfinite(LengthSquared) || LengthSquared <= 0.0f)
	{
		return false;
	}

	OutRay->Origin = Origin;
	OutRay->Direction = Direction * (1.0f / std::sqrt(LengthSquared));
	return true;
}

UCameraComponent* FGameViewportClient::FindPlayerCamera() const
{
	if (!World)
		return nullptr;
	if (APawn* Pawn = World->GetPlayerPawn())
	{
		if (ADefaultPawn* DefaultPawn = Cast<ADefaultPawn>(Pawn))
			if (UCameraComponent* Camera = DefaultPawn->GetCameraComponent())
				return Camera;
		for (UActorComponent* Component : Pawn->GetComponents())
			if (UCameraComponent* Camera = Cast<UCameraComponent>(Component))
				return Camera;
	}
	return nullptr;
}

void FGameViewportClient::SetWorld(UWorld* InWorld)
{
	if (World == InWorld)
		return;
	LostFocus();
	RenderData.ResetScene();
	CameraComponent = nullptr;
	World = InWorld;
	// 이전 월드의 카메라 뷰를 지우고 새 월드의 기본 캡처 정책으로 초기화
	LastRenderedView = {};
	MouseCaptureMode = World && World->IsPlayInEditor()
	                       ? EMouseCaptureMode::CapturePermanently
	                       : EMouseCaptureMode::NoCapture;
}

FSceneView FGameViewportClient::CalcSceneView(const FRect& InViewRect)
{
	FSceneView OutView;
	OutView.ViewIndex = 0;
	OutView.bGameView = true;
	OutView.ViewRect = InViewRect;

	Resize(
	    static_cast<uint32>(std::max(InViewRect.Width, 1.0f)),
	    static_cast<uint32>(std::max(InViewRect.Height, 1.0f)));

	const float Aspect = static_cast<float>(Width) / static_cast<float>(Height);

	if (!CameraComponent.IsValid() && World)
	{
		CameraComponent = FindPlayerCamera();

		if (!CameraComponent.IsValid() && World->GetMainCamera())
			CameraComponent = World->GetMainCamera()->GetCameraComponent();
	}

	if (World)
	{
		APlayerController* PC = World->GetPlayerController();
		APlayerCameraManager* PCM = PC ? PC->GetCameraManager() : nullptr;
		if (PCM && PCM->HasCameraCache())
		{
			FMinimalViewInfo POV = PCM->GetCameraCachePOV();
			POV.AspectRatio = Aspect;

			// 위치·회전·행렬
			OutView.ViewLocation = POV.Location;
			OutView.ViewRotation = POV.Rotation;
			OutView.ViewForward = POV.Rotation.Quaternion().GetForwardVector();
			OutView.ViewMatrix = POV.CalculateViewMatrix();
			OutView.ProjectionMatrix = POV.CalculateProjectionMatrix();
			OutView.ViewProjectionMatrix = OutView.ViewMatrix * OutView.ProjectionMatrix;
			// 렌즈 값
			OutView.FieldOfView = POV.FOV;
			OutView.AspectRatio = Aspect;
			OutView.NearClip = POV.NearClip;
			OutView.FarClip = POV.FarClip;
			OutView.OrthoWidth = POV.OrthoWidth;
			OutView.bIsPerspective = !POV.bIsOrthogonal;
			OutView.bIsWireframe = false;
			OutView.FinalPostProcessSettings.OverridePostProcessSettings(POV.PostProcessSettings, POV.PostProcessBlendWeight);

			// 프러스텀 후 반환
			OutView.Frustum = ExtractFrustumPlanes(OutView.ViewProjectionMatrix);
			OutView.FrustumCorners = GenerateFrustumCorners(OutView.ViewProjectionMatrix.Inverse());
			if (PCM->bEnableFading)
			{
				OutView.OverlayColor = PCM->FadeColor;
				OutView.OverlayColor.A = FMath::Clamp(PCM->FadeAmount, 0.0f, 1.0f);
			}
			OutView.LetterboxAmount = PCM->LetterboxAmount;
			OutView.LetterboxAspect = PCM->LetterboxAspect;
			OutView.VignetteIntensity = PCM->VignetteIntensity;

			return OutView;
		}
	}

	if (UCameraComponent* Camera = CameraComponent.Get())
	{
		Camera->SetAspectRatio(Aspect);

		OutView.ViewLocation = Camera->GetWorldLocation();
		OutView.ViewRotation = Camera->GetWorldRotation();
		OutView.ViewForward = OutView.ViewRotation.Quaternion().GetForwardVector();
		OutView.ViewMatrix = Camera->GetViewMatrix();
		OutView.ProjectionMatrix = Camera->GetProjectionMatrix();
		OutView.ViewProjectionMatrix = Camera->GetViewProjectionMatrix();
		OutView.FieldOfView = Camera->GetFieldOfView();
		OutView.AspectRatio = Aspect;
		OutView.NearClip = Camera->GetNearZ();
		OutView.FarClip = Camera->GetFarZ();
		OutView.OrthoWidth = Camera->GetOrthoWidth();
		OutView.bIsPerspective = !Camera->GetIsOrthogonal();
		OutView.bIsWireframe = false;
		OutView.FinalPostProcessSettings.OverridePostProcessSettings(Camera->GetPostProcessSettings(), Camera->PostProcessBlendWeight);
	}
	else
	{
		OutView.ViewLocation = FVector(-500.0f, -1000.0f, 1000.0f);
		OutView.ViewRotation = FRotator(30.0f, 45.0f, 0.0f);
		OutView.ViewForward = OutView.ViewRotation.Quaternion().GetForwardVector();
		OutView.FieldOfView = 60.0f;
		OutView.AspectRatio = Aspect;
		OutView.NearClip = 10.0f;
		OutView.FarClip = 100000.0f;
		OutView.bIsPerspective = true;
		OutView.bIsWireframe = false;
	}

	OutView.Frustum = ExtractFrustumPlanes(OutView.ViewProjectionMatrix);
	OutView.FrustumCorners = GenerateFrustumCorners(OutView.ViewProjectionMatrix.Inverse());

	return OutView;
}

void FGameViewportClient::SetCameraComponent(UCameraComponent* InCameraComponent)
{
	CameraComponent = InCameraComponent;
}

bool FGameViewportClient::Draw(FRenderer* Renderer, FUIRenderer* UIRenderer)
{
	if (!World || !Renderer || !Width || !Height)
	{
		LastRenderedView = {};
		return false;
	}

	// 카메라를 뷰·투영 행렬로 바꾼다.
	const FRect ViewRect{0.0f, 0.0f, static_cast<float>(Width), static_cast<float>(Height)};
	FSceneView SceneView = CalcSceneView(ViewRect);
	APlayerController* PC = World->GetPlayerController();
	if (PC)
	{
		float FilmAspect = FPhotoCameraState::FilmAspect;
		SceneView.PhotoFilterStyle = PC->GetPhotoViewFilter(FilmAspect);
		if (SceneView.PhotoFilterStyle != EMaterialRenderStyle::Default)
		{
			const FPhotoFrame Frame = FPhotoFrame::Centered(Width, Height, FPhotoCameraState::PuzzleFrameHeightOnScreen, FilmAspect);
			SceneView.PhotoFilterRect = Frame.ToRect();
		}
	}

	APlayerCameraManager* PCM = PC ? PC->GetCameraManager() : nullptr;
	auto* Photo = PCM ? Cast<UCameraModifier_Photo>(PCM->FindCameraModifierByClass(UCameraModifier_Photo::StaticClass())) : nullptr;
	if (PCM && PC->GetPawn() && PCM->GetViewTarget().Target.Get() == PC->GetPawn() &&
		!PCM->IsBlending() && (!Photo || !Photo->HasPendingCapture()))
		SceneView.FirstPersonPropOwner = PC;

	// 보이는 물체와 라이트를 모은 뒤 패스를 순서대로 실행해 ViewTargets에 그린다.
	FSceneRenderer SceneRenderer(World, SceneView, RenderData);
	FSceneRenderOptions Options = EngineShowFlags;
 if (Photo && Photo->GetAlpha() > 0.0f) {
  Options.ShowFlags.DepthOfField = true;
  Options.ShowFlags.Vignette = true;
  Options.ShowFlags.LensFlares = true;
 }
 SceneRenderer.InitViews(Renderer, Options);
 const bool bHasViewCamera = CameraComponent.IsValid() || (PCM && PCM->HasCameraCache());
 const bool bRendered = SceneRenderer.Render(Renderer, ViewTargets, Options,
	                            [this, UIRenderer, Renderer, Photo, PC, &SceneView](FScenePassCallbacks& Callbacks)
	                            {
		                            Callbacks.RewindVisual = {};
		                            if (PC)
		                            {
			                            PC->GetRewindVisualParams(Callbacks.RewindVisual.Strength,
			                                                      Callbacks.RewindVisual.TimeSeconds,
			                                                      Callbacks.RewindVisual.BandPhase);
		                            }
		                            // 게임 UI는 씬 위에 그려야 하므로 그 시점에 불릴 함수로 등록한다.
		                            Callbacks.Overlays.BeforeGameUI = [Photo, &SceneView](FTexture2D* Color) {
                                    if (Photo) Photo->ExecutePendingCapture(Color, SceneView);
                                };
		                            Callbacks.Overlays.GameUI = [this, UIRenderer, Renderer, Photo]
		                            {
                                    if (Photo && Photo->GetAlpha() > 0.0f) {
                                     float Luminance, EV;
                                     if (auto* Meter = Renderer->GetExposureMeter(); Meter && Meter->GetReading(&ViewTargets, Luminance, EV))
                                      Photo->SetMeterReading(Luminance, EV, EngineShowFlags.bGammaCorrection ? EngineShowFlags.DisplayGamma : 1.0f);
                                    }
			                            if (!UIRenderer)
				                            return;
			                            PaintUI(UIDrawList);
			                            UIRenderer->Render(UIDrawList, Width, Height);
		                            };

		                            // 에디터가 등록해 둔 디버그 요소가 있으면 같이 등록한다.
		                            if (DebugDrawDelegate)
			                            DebugDrawDelegate(SceneView, Callbacks.Overlays);
	                            });

 // 게임 렌더 타깃을 성공적으로 그린 실제 카메라 뷰만 다음 입력에 제공
 LastRenderedView = bRendered && bHasViewCamera ? SceneView.ToViewContext() : FViewContext{};
 return bRendered;
}

void FGameViewportClient::Resize(uint32 InWidth, uint32 InHeight)
{
	if (Width == InWidth && Height == InHeight && ViewTargets.IsValidFor(InWidth, InHeight))
	{
		return;
	}
	LastRenderedView = {};
	Width = InWidth;
	Height = InHeight;

	if (Width == 0 || Height == 0)
	{
		ViewTargets.Reset();
		return;
	}

	ViewTargets.Resize(Width, Height);
}

void FGameViewportClient::Reset()
{
	// PIE가 끝나면 화면에 남은 위젯을 정리한다.
	ClearViewportWidgets();

	RenderData.ResetScene();
	LastRenderedView = {};
	LostFocus();
	World = nullptr;
	GameInstance = nullptr;
	Engine = nullptr;
	CameraComponent = nullptr;

	ViewTargets.Reset();
	Width = 0;
	Height = 0;
}

void FGameViewportClient::AddViewportWidget(UUserWidget* Widget)
{
	if (!Widget || ViewportWidgets.Find(Widget) != INDEX_NONE)
		return;
	Widget->OwningViewport = this;

	// ZOrder가 같으면 나중에 추가한 것이 위에 온다.
	int32 Index = 0;
	while (Index < ViewportWidgets.Num() && ViewportWidgets[Index]->ZOrder <= Widget->ZOrder)
		++Index;
	ViewportWidgets.Insert(Widget, Index);
}

void FGameViewportClient::RemoveViewportWidget(UUserWidget* Widget)
{
	const int32 Index = ViewportWidgets.Find(Widget);
	if (Index == INDEX_NONE)
		return;
	ViewportWidgets.RemoveAt(Index);
	Widget->OwningViewport = nullptr;

	// 빠진 트리 안을 가리키고 있을 수 있으니 비운다.
	HoveredWidget = nullptr;
	PressedWidget = nullptr;
}

void FGameViewportClient::ClearViewportWidgets()
{
	const TArray<UUserWidget*> Widgets = ViewportWidgets;
	for (UUserWidget* Widget : Widgets)
		Widget->Destroy();
	ViewportWidgets.Empty();
	HoveredWidget = nullptr;
	PressedWidget = nullptr;
}

void FGameViewportClient::TickUI(float DeltaTime)
{
	// Tick 중에 위젯이 스스로 빠질 수 있어 복사본으로 돈다.
	const TArray<UUserWidget*> Widgets = ViewportWidgets;
	for (UUserWidget* Widget : Widgets)
		Widget->Tick(DeltaTime);
}

void FGameViewportClient::PaintUI(FUIDrawList& DrawList)
{
	DrawList.Reset();
	if (Width == 0 || Height == 0)
		return;

	const FUIGeometry Screen{FUIRect{0.0f, 0.0f, static_cast<float>(Width), static_cast<float>(Height)},
	                         static_cast<float>(Height) / UIDesignHeight};
	for (UUserWidget* Widget : ViewportWidgets)
	{
		Widget->Arrange(Screen);
		Widget->Paint(DrawList, 1.0f);
	}
}

UWidget* FGameViewportClient::HitTestUI(float X, float Y) const
{
	for (auto It = ViewportWidgets.rbegin(); It != ViewportWidgets.rend(); ++It)
		if (UWidget* Hit = (*It)->HitTest(X, Y))
			return Hit;
	return nullptr;
}

bool FGameViewportClient::HandleUIMouseMove(int32 X, int32 Y)
{
	UIMouseX = X;
	UIMouseY = Y;

	UWidget* Hit = HitTestUI(static_cast<float>(X), static_cast<float>(Y));
	if (Hit != HoveredWidget)
	{
		if (HoveredWidget)
			HoveredWidget->OnMouseLeave();
		HoveredWidget = Hit;
		if (HoveredWidget)
			HoveredWidget->OnMouseEnter();
	}
	return false; // 마우스 이동은 카메라도 써야 하므로 소비하지 않는다
}

bool FGameViewportClient::HandleUIKey(int32 Key, bool bDown)
{
	if (Key != static_cast<int32>(EKeyCode::LButton))
		return false;

	const float X = static_cast<float>(UIMouseX);
	const float Y = static_cast<float>(UIMouseY);
	if (bDown)
	{
		UWidget* Hit = HitTestUI(X, Y);
		if (Hit && Hit->OnMouseButtonDown())
		{
			PressedWidget = Hit;
			return true; // 버튼을 눌렀으면 게임으로 넘기지 않는다
		}
		return false;
	}

	if (!PressedWidget)
		return false;
	PressedWidget->OnMouseButtonUp(PressedWidget->GetCachedRect().Contains(X, Y));
	PressedWidget = nullptr;
	return true;
}

bool FGameViewportClient::HandleUIAxis(EGameInputAxis AxisKey, float Delta)
{
	return false; // 스크롤 박스를 만들 때 휠을 여기서 처리한다
}
