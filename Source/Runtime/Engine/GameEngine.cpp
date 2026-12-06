#include "EnginePCH.h"
#include "GameEngine.h"

#include "Launch/LaunchEngineLoop.h"
#include "Core/CoreGlobals.h"
#include "Core/Window.h"
#include "Core/Stats/LightweightStats.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "GameFramework/PlayerController.h"
#include "Input/InputSystem.h"
#include "Input/GameKeyboardInput.h"
#include "Render/RenderCommand.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderer.h"
#include "Render/Swapchain.h"
#include "Render/Texture2D.h"
#include "Audio/AudioDevice.h"
#include "Physics/PhysicsStats.h"
namespace
{
	constexpr const char* GameConfigPath = "Config/DefaultGame.ini";
}

FEngineConfig UGameEngine::GetConfig() const
{
	Settings = FGameSettings::Load(GameConfigPath);

	FEngineConfig Desc;
	Desc.Title = Settings.WindowTitle.c_str(); // 이 객체(클래스 기본 객체)가 살아 있는 동안 유효하다.
	Desc.Width = Settings.Width;
	Desc.Height = Settings.Height;
	Desc.bBorderless = Settings.bBorderless;
	Desc.SyncInterval = Settings.bVSync ? 1 : 0;
	// 3D는 게임 뷰포트의 오프스크린 타깃에 그리고 백버퍼로는 복사만 한다.
	Desc.bCreateDepthBuffer = false;
	// Escape is delivered to game logic; the runtime does not bind it to exit.
	Desc.bExitOnEscape = false;
	Desc.SplashImage = "Engine/Splash/KurisuSplash.png";
	return Desc;
}

bool UGameEngine::Init()
{
	if (!Super::Init())
		return false;

	// GetConfig는 GEngine이 생기기 전에 클래스 기본 객체에서 불린다. 실제 엔진 객체는 여기서 설정을 읽는다.
	Settings = FGameSettings::Load(GameConfigPath);
	if (FAudioDevice* AudioDevice = GetMainAudioDevice())
		AudioDevice->SetTransientPrimaryVolume(Settings.MasterVolume);

	UIRenderer = MakeUnique<FUIRenderer>();
	UIRenderer->Init();

	return true;
}

bool UGameEngine::Start()
{
	if (!OpenStartupMap(Settings.StartupMap))
	{
		const FString Message = "Cannot open startup map:\n" + Settings.StartupMap +
		                        "\n\nCheck GameDefaultMap in Config/DefaultGame.ini and the Scenes folder.";
		MessageBoxW(GetEngineLoop().GetMainWindow()->GetHandle(), std::wstring(Message.begin(), Message.end()).c_str(), L"Kurisu Engine", MB_OK | MB_ICONERROR);
		return false;
	}

	return true;
}

// 한 프레임의 순서: 맵 전환, 뷰포트 영역, 입력, 월드, 오디오, UI, 렌더.
void UGameEngine::Tick(float DeltaTime)
{
	FWorldContext* Context = GetWorldContextFromType(EWorldType::Game);
	if (!Context)
		return;

	// 지난 프레임에 요청된 맵 전환을 월드 Tick 전에 처리한다.
	TickWorldTravel(*Context);
	if (!Context->World() || !Context->GameViewport)
		return;
	FGameViewportClient& Viewport = *Context->GameViewport;
	UWorld* World = Context->World();

	HWND WindowHandle = GetEngineLoop().GetMainWindow()->GetHandle();

	RECT ClientRect{};
	POINT ClientOrigin{0, 0};

	if (::GetClientRect(WindowHandle, &ClientRect) &&
	    ::ClientToScreen(WindowHandle, &ClientOrigin))
	{
		Viewport.SetRect(FRect{
		    static_cast<float>(ClientOrigin.x),
		    static_cast<float>(ClientOrigin.y),
		    static_cast<float>(ClientRect.right - ClientRect.left),
		    static_cast<float>(ClientRect.bottom - ClientRect.top)});
	}

	DispatchInput(Viewport, DeltaTime);

	World->Tick(DeltaTime);
	if (FAudioDevice* AudioDevice = GetMainAudioDevice())
	{
		if (APlayerController* PC = World->GetPlayerController())
		{
			FVector Location, Front, Right;
			PC->GetAudioListenerPosition(Location, Front, Right);
			AudioDevice->SetListener(World, Location, Front, Right);
		}
		AudioDevice->Update(true);
	}
	Viewport.TickUI(DeltaTime);
	RedrawViewports(Viewport);
	FStatRegistry::EndFrame();
	PhysicsStats::GCounters.EndFrame();
}

bool UGameEngine::OpenStartupMap(const FString& MapPath)
{
	if (FWorldContext* Previous = GetWorldContextFromType(EWorldType::Game))
		DestroyWorldContext(Previous->World());

	FWorldContext& Context = CreateNewWorldContext(EWorldType::Game);
	UGameInstance* GameInstance = NewObject<UGameInstance>();
	GameInstance->SetWorldContext(&Context);
	if (!GameInstance->InitializeStandalone(MapPath) || !GameInstance->StartGameInstance())
	{
		DestroyWorldContext(Context.World());
		return false;
	}
	KRS_LOG(Info, "Game map loaded: {}", MapPath);
	return true;
}

void UGameEngine::DispatchInput(FGameViewportClient& Viewport, float DeltaTime)
{
	// 이번 프레임의 입력을 받기 전에 지난 프레임의 미소비 클릭 정리
	const UWorld* World = Viewport.GetWorld();
	APlayerController* PC = World ? World->GetPlayerController() : nullptr;
	if (PC)
	{
		PC->ResetFrameInput();
	}

	const HWND WindowHandle = GetEngineLoop().GetMainWindow()->GetHandle();

	// 다른 창이 앞에 있거나 최소화 상태면 캡처를 풀고 눌린 키를 모두 놓은 것으로 처리한다.
	if (::GetForegroundWindow() != WindowHandle || ::IsIconic(WindowHandle))
	{
		EndMouseCapture(WindowHandle);
		Viewport.LostFocus();
		return;
	}

	const bool bUseUncapturedMouse = Viewport.GetMouseCaptureMode() == EMouseCaptureMode::NoCapture;
	bool bCaptureStartedThisFrame = false;
	if (bUseUncapturedMouse)
	{
		EndMouseCapture(WindowHandle);
	}
	else if (!bMouseCaptured)
	{
		BeginMouseCapture(WindowHandle);
		bCaptureStartedThisFrame = bMouseCaptured;
	}

	// 기본 커서 표시는 캡처 상태를 따르고 컨트롤러의 명시적 표시 요청이 있으면 적용한다.
	const bool bDefaultVisible = !bMouseCaptured;
	Viewport.ApplyMouseCursorVisibility(PC ? PC->ShouldShowMouseCursor(bDefaultVisible) : bDefaultVisible);

	DispatchGameKeyboardInput([&](int32 Key, bool bDown)
	                          { Viewport.InputKey(nullptr, Key, bDown); });
	if (FInputSystem::IsKeyPressed(EKeyCode::Escape))
		Viewport.InputKey(nullptr, static_cast<int32>(EKeyCode::Escape), true);
	if (FInputSystem::IsKeyReleased(EKeyCode::Escape))
		Viewport.InputKey(nullptr, static_cast<int32>(EKeyCode::Escape), false);

	Viewport.MouseMove(nullptr, FInputSystem::GetMouseX(), FInputSystem::GetMouseY());

	constexpr EMouseButton MouseButtons[] = {EMouseButton::Left, EMouseButton::Right};
	for (EMouseButton Button : MouseButtons)
	{
		const int32 Key = Button == EMouseButton::Left
		                      ? static_cast<int32>(EKeyCode::LButton)
		                      : static_cast<int32>(EKeyCode::RButton);
		if (FInputSystem::IsMousePressed(Button))
			Viewport.InputKey(nullptr, Key, true);
		if (FInputSystem::IsMouseReleased(Button))
			Viewport.InputKey(nullptr, Key, false);
	}

	float MouseX = static_cast<float>(FInputSystem::GetMouseDeltaX());
	float MouseY = static_cast<float>(FInputSystem::GetMouseDeltaY());
	if (bMouseCaptured)
	{
		// 캡처 중에는 WM_MOUSEMOVE 좌표 차 대신 "지난 프레임에 놓아 둔 중앙에서 얼마나 움직였나"를 쓴다.
		// 커서가 가장자리에 닿아 이동량이 0이 되거나 창 밖으로 나가는 일이 없다.
		POINT Cursor{};
		if (::GetCursorPos(&Cursor))
		{
			MouseX = static_cast<float>(Cursor.x - CaptureCenterX);
			MouseY = static_cast<float>(Cursor.y - CaptureCenterY);
		}
		if (bCaptureStartedThisFrame || !RecenterMouseCapture(WindowHandle))
		{
			if (!bCaptureStartedThisFrame)
				EndMouseCapture(WindowHandle);
			MouseX = MouseY = 0.0f;
		}
	}

	Viewport.InputAxis(nullptr, 0, EGameInputAxis::MouseX, MouseX, DeltaTime);
	Viewport.InputAxis(nullptr, 0, EGameInputAxis::MouseY, MouseY, DeltaTime);
	if (const int32 WheelDelta = FInputSystem::GetWheelDelta())
		Viewport.InputAxis(nullptr, 0, EGameInputAxis::MouseWheel, static_cast<float>(WheelDelta), DeltaTime);
}

bool UGameEngine::GetCaptureScreenRect(HWND WindowHandle, int32& OutLeft, int32& OutTop, int32& OutRight, int32& OutBottom) const
{
	if (!WindowHandle)
		return false;
	RECT Client{};
	if (!::GetClientRect(WindowHandle, &Client))
		return false;
	POINT TopLeft{Client.left, Client.top};
	POINT BottomRight{Client.right, Client.bottom};
	if (!::ClientToScreen(WindowHandle, &TopLeft) || !::ClientToScreen(WindowHandle, &BottomRight))
		return false;
	OutLeft = TopLeft.x;
	OutTop = TopLeft.y;
	OutRight = BottomRight.x;
	OutBottom = BottomRight.y;
	return OutRight - OutLeft > 2 && OutBottom - OutTop > 2;
}

bool UGameEngine::RecenterMouseCapture(HWND WindowHandle)
{
	int32 Left, Top, Right, Bottom;
	if (!GetCaptureScreenRect(WindowHandle, Left, Top, Right, Bottom))
		return false;
	// 창 이동·크기 변경을 따라가도록 매 프레임 다시 가둔다.
	const RECT Clip{Left, Top, Right, Bottom};
	if (::ClipCursor(&Clip) == FALSE)
		return false;
	CaptureCenterX = (Left + Right) / 2;
	CaptureCenterY = (Top + Bottom) / 2;
	::SetCursorPos(CaptureCenterX, CaptureCenterY);
	return true;
}

void UGameEngine::BeginMouseCapture(HWND WindowHandle)
{
	if (bMouseCaptured || !RecenterMouseCapture(WindowHandle))
		return;
	bMouseCaptured = true;
}

void UGameEngine::EndMouseCapture(HWND WindowHandle)
{
	if (!bMouseCaptured)
		return;
	bMouseCaptured = false;
	::ClipCursor(nullptr);

	// 캡처 중 SetCursorPos가 만든 이동이 풀린 직후 델타로 튀지 않게 현재 위치로 맞춘다.
	POINT Cursor{};
	if (WindowHandle && ::GetCursorPos(&Cursor) && ::ScreenToClient(WindowHandle, &Cursor))
		FInputSystem::SyncMousePosition(Cursor.x, Cursor.y);
}

// 게임 뷰포트를 다시 그린다. UE의 UGameEngine::RedrawViewports와 같은 자리다.
// 그리는 일은 뷰포트 클라이언트의 Draw가 하고, 여기서는 크기를 맞추고 결과를 백버퍼로 옮긴다.
void UGameEngine::RedrawViewports(FGameViewportClient& Viewport)
{
	FEngineLoop& Loop = GetEngineLoop();
	const uint32 Width = Loop.GetViewportWidth();
	const uint32 Height = Loop.GetViewportHeight();
	if (!Width || !Height)
		return;

	// 크기가 같으면 아무것도 하지 않으므로 매 프레임 불러도 된다. 창 크기 변경도 여기서 따라간다.
	Viewport.Resize(Width, Height);

	// 게임 설정 파일에서 읽은 렌더 설정을 뷰포트에 넘긴다.
	Viewport.EngineShowFlags = Settings.RenderOptions;

	if (!Viewport.Draw(Loop.GetRenderer(), UIRenderer.get()))
		return;

	// FXAA를 켜면 SceneColor가 FXAA 결과로 바뀌어 있다. PIE 별도 창과 같은 방식으로 복사한다.
	FTexture2D* Backbuffer = Loop.GetSwapchain()->GetBackbuffer();
	FTexture2D* SceneColor = Viewport.GetColorTarget();
	if (!Backbuffer || !SceneColor ||
	    Backbuffer->GetWidth() != SceneColor->GetWidth() || Backbuffer->GetHeight() != SceneColor->GetHeight())
		return;
	FRenderDevice::Get()->GetContext()->CopyResource(Backbuffer->GetRawPtr(), SceneColor->GetRawPtr());
}

// UObject 일괄 삭제와 Device 해제 전에 월드와 GPU 자원을 먼저 정리한다.
void UGameEngine::PreExit()
{
	HWND WindowHandle = GetEngineLoop().GetMainWindow() ? GetEngineLoop().GetMainWindow()->GetHandle() : nullptr;
	EndMouseCapture(WindowHandle);
	if (FWorldContext* Context = GetWorldContextFromType(EWorldType::Game))
		DestroyWorldContext(Context->World());
	UIRenderer.reset();
}
