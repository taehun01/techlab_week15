#include "EnginePCH.h"
#include "Gameplay/MainMenu/MainMenu.h"

#include "Asset/AssetManager.h"
#include "Audio/AudioDevice.h"
#include "Core/Window.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/GameplayStatics.h"
#include "Engine/World.h"
#include "Gameplay/PhotoPuzzle/PhotoAudio.h"
#include "Launch/LaunchEngineLoop.h"
#include "Text/Font.h"
#include "UI/PanelWidget.h"
#include "UI/TextBlock.h"

namespace
{
	const FLinearColor BackgroundColor(0.055f, 0.055f, 0.06f, 1.0f);
	const FLinearColor TextColor(0.93f, 0.93f, 0.93f, 1.0f);
	const FLinearColor DimTextColor(0.62f, 0.62f, 0.64f, 1.0f);
	const FLinearColor HighlightColor(0.94f, 0.36f, 0.94f, 1.0f); // 참고 화면의 분홍
	const FLinearColor CircleColor(0.50f, 0.50f, 0.51f, 1.0f);
	const FLinearColor IconColor(0.10f, 0.10f, 0.11f, 1.0f);
	const FLinearColor PanelColor(0.02f, 0.02f, 0.025f, 0.97f);

	const char* FontPath = "Engine/Fonts/Pretendard.json";
	const char* FirstStage = "VF_00_PrologueHub";

	// 디자인 해상도(높이 1080) 기준 크기
	constexpr float WindowSize = 840.0f;
	constexpr float ShotInsetX = 110.0f;
	constexpr float ShotInsetTop = 90.0f;
	constexpr float ShotSize = WindowSize - ShotInsetX * 2.0f;
	constexpr float BracketInset = 58.0f;
	constexpr float BracketArm = 110.0f;
	constexpr float BracketThickness = 14.0f;
	constexpr float MenuAnchorX = 0.60f; // 화면 폭 비율
	constexpr float ButtonWidth = 620.0f;
	constexpr float ButtonHeight = 110.0f;
	constexpr float ButtonSpacing = 170.0f;
	constexpr float CircleSize = 104.0f;
	constexpr float IconSize = 62.0f;
	constexpr float PanelWidth = 700.0f;
	constexpr float PanelHeight = 640.0f;
	// 설정 패널 줄 배치 (패널 왼쪽 위 기준)
	constexpr float SettingRowTop = 165.0f;
	constexpr float SettingRowHeight = 90.0f;
	constexpr float ArrowSize = 64.0f;
	constexpr float ArrowLeftX = 300.0f;
	constexpr float ArrowRightX = PanelWidth - 60.0f - ArrowSize;
	constexpr float VolumeStep = 0.1f;
	constexpr double QuitAudioBufferSeconds = 0.03;

	// 일시 정지 메뉴 (디자인 해상도 기준)
	const FLinearColor ScreenDimColor(0.0f, 0.0f, 0.0f, 0.30f);
	const FLinearColor FilmColor(0.47f, 0.22f, 0.13f, 0.86f);    // 뒤 장면이 살짝 비치는 테라코타 필름
	const FLinearColor FilmShadeColor(0.0f, 0.0f, 0.0f, 0.10f);  // 필름 가장자리 띠
	const FLinearColor SprocketColor(0.05f, 0.04f, 0.04f, 0.78f);
	const FLinearColor EdgeCodeColor(0.04f, 0.03f, 0.03f, 0.85f);
	const FLinearColor ScanLineColor(1.0f, 0.85f, 0.75f, 0.035f);
	const FLinearColor LensColor(1.0f, 0.90f, 0.85f, 0.13f);
	constexpr float FilmWidth = 760.0f;
	constexpr float FilmEdgeWidth = 118.0f;     // 구멍이 뚫린 양쪽 띠 폭
	constexpr float SprocketWidth = 74.0f;
	constexpr float SprocketHeight = 54.0f;
	constexpr float SprocketStep = 118.0f;
	constexpr float SprocketInset = 30.0f;
	constexpr float EdgeCodeWidth = 14.0f;      // 오른쪽 끝 바코드 열
	constexpr float EdgeCodeStep = 13.0f;
	constexpr float ScanLineStep = 5.0f;
	constexpr float LensSize = 560.0f;
	constexpr float LensCenterY = 0.08f;        // 화면 가운데에서 아래로 (화면 높이 비율)
	constexpr float PauseTitleTop = 60.0f;
	constexpr float FakeBoldOffset = 1.2f;      // 글꼴에 굵은체가 없어 1px 옆에 한 번 더 그린다

	// 굵게 보이게 같은 글자를 살짝 옆에 겹쳐 그린다
	void AddBoldText(FUIDrawList& DrawList, const FUIRect& Rect, const FString& Text, const UFont& Font, float Size,
	                 const FLinearColor& Color, int32 Justify, float S)
	{
		DrawList.AddText(Rect, Text, Font, Size, Color, Justify);
		DrawList.AddText({ Rect.X + FakeBoldOffset * S, Rect.Y, Rect.W, Rect.H }, Text, Font, Size, Color, Justify);
	}
	constexpr float PauseItemWidth = 500.0f;
	constexpr float PauseItemHeight = 90.0f;
	constexpr float PauseItemSpacing = 130.0f;
	constexpr float PlainIconSize = 64.0f;
	const char* MainMenuMap = "MainMenu";

	// 스테이지 파일 이름에서 챕터 제목을 고른다 (VF_05_Ch2…, VF_06_Ch3…, VF_StyleJourney). 처음 연 월드는 URL이 비어 있다.
	FString GetChapterTitle(const UWorld* World)
	{
		const FString Map = World ? World->URL.Map : FString();
		if (Map.find("Ch3") != FString::npos || Map.find("StyleJourney") != FString::npos)
			return "챕터 3";
		if (Map.find("Ch2") != FString::npos)
			return "챕터 2";
		if (Map.find("VF_") != FString::npos)
			return "챕터 1";
		return "일시 정지";
	}

	void QuitGame(const UWorld* World)
	{
		// 에디터 PIE에서 PostQuitMessage를 부르면 에디터가 닫히므로 패키지 게임에서만 끈다.
		if (World && World->GetWorldType() == EWorldType::PIE)
		{
			KRS_LOG(Info, "[MainMenu] 나가기: PIE에서는 종료하지 않습니다.");
			return;
		}
		PostQuitMessage(0);
	}

	// 클릭음을 재생하고 패키지 게임의 종료를 짧게 지연한다.
	void QuitAfterMenuClick(UWorld* World, double& QuitAtSeconds)
	{
		if (QuitAtSeconds > 0.0)
			return;

		const float Duration = PhotoAudio::PlayOneShot(World, PhotoAudio::EEvent::MenuClick);
		if (Duration > 0.0f && World && World->GetWorldType() != EWorldType::PIE)
			QuitAtSeconds = FPlatformTime::Seconds() + Duration + QuitAudioBufferSeconds;
		else
			QuitGame(World);
	}

	void PaintPanelBox(FUIDrawList& DrawList, const FUIRect& Box, float S, float Opacity)
	{
		DrawList.AddRect(Box, FLinearColor(PanelColor.R, PanelColor.G, PanelColor.B, PanelColor.A * Opacity));
		DrawList.AddRect({ Box.X, Box.Y, Box.W, 6.0f * S }, FLinearColor(HighlightColor.R, HighlightColor.G, HighlightColor.B, HighlightColor.A * Opacity));
	}

	struct FResolutionOption
	{
		uint32 Width, Height;
	};
	constexpr FResolutionOption Resolutions[] = {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}};

	int32 FindResolutionIndex(uint32 Width, uint32 Height)
	{
		for (int32 Index = 0; Index < static_cast<int32>(std::size(Resolutions)); ++Index)
			if (Resolutions[Index].Width == Width && Resolutions[Index].Height == Height)
				return Index;
		return -1;
	}

	UTexture2D* LoadUITexture(const char* Path)
	{
		return UAssetManager::Get().LoadTexture(Path, false); // UI 텍스처는 밉맵이 필요 없다
	}

	FLinearColor WithOpacity(FLinearColor Color, float Opacity)
	{
		Color.A *= Opacity;
		return Color;
	}

	// 사진 안쪽 네 모서리의 ㄱ자 프레임
	void AddCornerBrackets(FUIDrawList& DrawList, const FUIRect& Rect, float S, const FLinearColor& Color)
	{
		const float L = Rect.X + BracketInset * S;
		const float T = Rect.Y + BracketInset * S;
		const float R = Rect.X + Rect.W - BracketInset * S;
		const float B = Rect.Y + Rect.H - BracketInset * S;
		const float Arm = BracketArm * S;
		const float Th = BracketThickness * S;

		DrawList.AddRect({ L, T, Arm, Th }, Color);
		DrawList.AddRect({ L, T, Th, Arm }, Color);
		DrawList.AddRect({ R - Arm, T, Arm, Th }, Color);
		DrawList.AddRect({ R - Th, T, Th, Arm }, Color);
		DrawList.AddRect({ L, B - Th, Arm, Th }, Color);
		DrawList.AddRect({ L, B - Arm, Th, Arm }, Color);
		DrawList.AddRect({ R - Arm, B - Th, Arm, Th }, Color);
		DrawList.AddRect({ R - Th, B - Arm, Th, Arm }, Color);
	}
}

// 커서가 버튼으로 들어올 때 호버음을 한 번 재생한다.
void UMenuSoundButton::OnMouseEnter()
{
	if (!bMenuHovered && SoundWorld)
		PhotoAudio::PlayOneShot(SoundWorld, PhotoAudio::EEvent::MenuHover);
	bMenuHovered = true;
	Super::OnMouseEnter();
}

// 커서가 버튼을 벗어나면 다음 진입에서 다시 호버음을 재생할 수 있게 한다.
void UMenuSoundButton::OnMouseLeave()
{
	bMenuHovered = false;
	Super::OnMouseLeave();
}

void UMainMenuButton::Setup(const FString& InLabel, const FString& IconPath, bool bInPlain)
{
	Label = InLabel;
	bPlain = bInPlain;
	Icon = LoadUITexture(IconPath.c_str());
	if (!bPlain)
		Circle = LoadUITexture("Content/MainMenu/Circle.png");
	Font = UAssetManager::GetAssetByPath<UFont>(FontPath);
}

void UMainMenuButton::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;
	const float Opacity = ParentOpacity * RenderOpacity;
	const float S = CachedScale;
	const FUIRect& R = CachedRect;
	const FLinearColor LabelColor = bMenuHovered ? HighlightColor : TextColor;

	if (bPlain)
	{
		const float IconPx = PlainIconSize * S;
		if (Icon)
			DrawList.AddImage({ R.X, R.Y + (R.H - IconPx) * 0.5f, IconPx, IconPx }, Icon, WithOpacity(LabelColor, Opacity));
		if (Font)
		{
			const float TextX = R.X + IconPx + 26.0f * S;
			AddBoldText(DrawList, { TextX, R.Y, R.X + R.W - TextX, R.H }, Label, *Font, 46.0f * S, WithOpacity(LabelColor, Opacity), 0, S);
		}
		return;
	}

	const float Diameter = CircleSize * S;
	const FUIRect CircleRect{ R.X, R.Y + (R.H - Diameter) * 0.5f, Diameter, Diameter };
	if (Circle)
		DrawList.AddImage(CircleRect, Circle, WithOpacity(bMenuHovered ? HighlightColor : CircleColor, Opacity));
	if (Icon)
	{
		const float IconPx = IconSize * S;
		const FUIRect IconRect{ CircleRect.X + (Diameter - IconPx) * 0.5f, CircleRect.Y + (Diameter - IconPx) * 0.5f, IconPx, IconPx };
		DrawList.AddImage(IconRect, Icon, WithOpacity(IconColor, Opacity));
	}
	if (Font)
	{
		const float TextX = R.X + Diameter + 34.0f * S;
		DrawList.AddText({ TextX, R.Y, R.X + R.W - TextX, R.H }, Label, *Font, 62.0f * S, WithOpacity(LabelColor, Opacity), 0);
	}
}

// ---------------------------------------------------------------- 설정 패널

FVector2 USettingsPanel::GetPanelSize()
{
	return FVector2(PanelWidth, PanelHeight);
}

void USettingsPanel::Init(UWorld* InWorld, bool bApplySavedVolume)
{
	World = InWorld;
	Font = UAssetManager::GetAssetByPath<UFont>(FontPath);

	// 저장된 값이 없으면 지금 시작 설정(DefaultGame.ini)을 기준으로 한다.
	if (!FGameUserSettings::Load(UserSettings))
	{
		const FGameSettings Defaults = FGameSettings::Load("Config/DefaultGame.ini");
		UserSettings.bFullscreen = Defaults.bBorderless && Defaults.Width == 0;
		if (Defaults.Width > 0 && Defaults.Height > 0)
		{
			UserSettings.Width = Defaults.Width;
			UserSettings.Height = Defaults.Height;
		}
	}
	if (bApplySavedVolume)
		if (FAudioDevice* AudioDevice = GEngine ? GEngine->GetMainAudioDevice() : nullptr)
			AudioDevice->SetTransientPrimaryVolume(UserSettings.MasterVolume);

	for (int32 Index = 0; Index < static_cast<int32>(ESetting::Count); ++Index)
		AddSettingArrows(static_cast<ESetting>(Index));

	// 패널 안 아래쪽의 돌아가기 버튼
	auto* Back = NewObject<UMainMenuButton>(this);
	Back->Setup("돌아가기", "Content/MainMenu/Icon_Back.png");
	Back->SetSoundWorld(World);
	Back->Offsets = FVector4(60.0f, PanelHeight - 100.0f - ButtonHeight * 0.5f, PanelWidth - 120.0f, ButtonHeight);
	Back->OnClicked = [this]()
	{
		PhotoAudio::PlayOneShot(World, PhotoAudio::EEvent::MenuClick);
		if (OnClosed)
			OnClosed();
	};
	AddChild(Back);
}

void USettingsPanel::AddSettingArrows(ESetting Setting)
{
	const float RowY = SettingRowTop + static_cast<int32>(Setting) * SettingRowHeight + (SettingRowHeight - ArrowSize) * 0.5f;
	for (const int32 Direction : {-1, +1})
	{
		auto* Arrow = NewObject<UMenuSoundButton>(this);
		Arrow->SetSoundWorld(World);
		Arrow->Offsets = FVector4(Direction < 0 ? ArrowLeftX : ArrowRightX, RowY, ArrowSize, ArrowSize); // 패널 왼쪽 위 기준
		Arrow->NormalColor = FLinearColor(0.20f, 0.20f, 0.22f, 1.0f);
		Arrow->HoveredColor = HighlightColor;
		Arrow->PressedColor = FLinearColor(0.60f, 0.20f, 0.60f, 1.0f);
		Arrow->OnClicked = [this, Setting, Direction]() { ChangeSetting(Setting, Direction); };

		auto* Label = NewObject<UTextBlock>(Arrow);
		Label->Anchors = FVector4(0.0f, 0.0f, 1.0f, 1.0f);
		Label->Offsets = FVector4(0.0f, 0.0f, 0.0f, 0.0f);
		Label->SetText(Direction < 0 ? "<" : ">");
		Label->FontSize = 40.0f;
		Label->Justification = 1;
		Arrow->AddChild(Label);

		AddChild(Arrow);
	}
}

void USettingsPanel::ChangeSetting(ESetting Setting, int32 Direction)
{
	switch (Setting)
	{
	case ESetting::Resolution:
	{
		const int32 Count = static_cast<int32>(std::size(Resolutions));
		const int32 Current = FindResolutionIndex(UserSettings.Width, UserSettings.Height);
		// 목록에 없는 해상도(ini에서 직접 고친 값)에서는 첫/마지막 항목으로 간다
		const int32 Next = Current < 0 ? (Direction > 0 ? 0 : Count - 1) : (Current + Direction + Count) % Count;
		UserSettings.Width = Resolutions[Next].Width;
		UserSettings.Height = Resolutions[Next].Height;
		break;
	}
	case ESetting::Fullscreen:
		UserSettings.bFullscreen = !UserSettings.bFullscreen;
		break;
	case ESetting::Volume:
		UserSettings.MasterVolume = FMath::Clamp(std::round((UserSettings.MasterVolume + Direction * VolumeStep) * 10.0f) / 10.0f, 0.0f, 1.0f);
		if (FAudioDevice* AudioDevice = GEngine ? GEngine->GetMainAudioDevice() : nullptr)
			AudioDevice->SetTransientPrimaryVolume(UserSettings.MasterVolume);
		break;
	default:
		return;
	}

	PhotoAudio::PlayOneShot(World, PhotoAudio::EEvent::MenuClick);
	if (Setting != ESetting::Volume)
		ApplyWindowSettings();
	UserSettings.Save();
}

bool USettingsPanel::IsPlayInEditor() const
{
	return World && World->GetWorldType() == EWorldType::PIE;
}

void USettingsPanel::ApplyWindowSettings() const
{
	if (IsPlayInEditor() || !GEngine)
		return;
	HWND Window = GEngine->GetEngineLoop().GetMainWindow()->GetHandle();
	MONITORINFO Monitor{sizeof(MONITORINFO)};
	if (!::GetMonitorInfoW(::MonitorFromWindow(Window, MONITOR_DEFAULTTONEAREST), &Monitor))
		return;

	// 스타일을 바꾼 뒤 SWP_FRAMECHANGED로 다시 배치하면 WM_SIZE가 와서 엔진이 스왑체인 크기를 맞춘다.
	if (UserSettings.bFullscreen)
	{
		const RECT& M = Monitor.rcMonitor;
		::SetWindowLongPtrW(Window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
		::SetWindowPos(Window, HWND_TOP, M.left, M.top, M.right - M.left, M.bottom - M.top, SWP_FRAMECHANGED);
		return;
	}

	RECT Rect{0, 0, static_cast<LONG>(UserSettings.Width), static_cast<LONG>(UserSettings.Height)};
	::AdjustWindowRect(&Rect, WS_OVERLAPPEDWINDOW, FALSE);
	const int32 W = Rect.right - Rect.left;
	const int32 H = Rect.bottom - Rect.top;
	const RECT& Work = Monitor.rcWork;
	const int32 X = Work.left + std::max(0, static_cast<int32>((Work.right - Work.left - W) / 2));
	const int32 Y = Work.top + std::max(0, static_cast<int32>((Work.bottom - Work.top - H) / 2));
	::SetWindowLongPtrW(Window, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
	::SetWindowPos(Window, HWND_TOP, X, Y, W, H, SWP_FRAMECHANGED);
}

FString USettingsPanel::GetSettingValueText(ESetting Setting) const
{
	switch (Setting)
	{
	case ESetting::Resolution:
		return std::to_string(UserSettings.Width) + " x " + std::to_string(UserSettings.Height);
	case ESetting::Fullscreen:
		return UserSettings.bFullscreen ? "켜짐" : "꺼짐";
	case ESetting::Volume:
		return std::to_string(static_cast<int32>(UserSettings.MasterVolume * 100.0f + 0.5f)) + "%";
	default:
		return {};
	}
}

void USettingsPanel::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;
	const float Opacity = ParentOpacity * RenderOpacity;
	const FUIRect& Box = CachedRect;
	const float S = CachedScale;
	PaintPanelBox(DrawList, Box, S, Opacity);

	if (Font)
	{
		const float PadX = 60.0f * S;
		const FUIRect TitleRect{ Box.X + PadX, Box.Y + 40.0f * S, Box.W - PadX * 2.0f, 90.0f * S };
		DrawList.AddText(TitleRect, "설정", *Font, 64.0f * S, WithOpacity(TextColor, Opacity), 0);
		const char* RowLabels[] = {"해상도", "전체화면", "소리"};
		for (int32 Row = 0; Row < static_cast<int32>(ESetting::Count); ++Row)
		{
			const float RowY = Box.Y + (SettingRowTop + Row * SettingRowHeight) * S;
			const float RowH = SettingRowHeight * S;
			DrawList.AddText({ TitleRect.X, RowY, (ArrowLeftX - 60.0f) * S, RowH }, RowLabels[Row], *Font, 38.0f * S,
				WithOpacity(TextColor, Opacity), 0);
			// 해상도는 전체화면이면 창 모드로 돌아갈 때 쓰는 값이라 흐리게 보인다
			const bool bDim = Row == static_cast<int32>(ESetting::Resolution) && UserSettings.bFullscreen;
			const float ValueX = Box.X + (ArrowLeftX + ArrowSize) * S;
			DrawList.AddText({ ValueX, RowY, (ArrowRightX - ArrowLeftX - ArrowSize) * S, RowH },
				GetSettingValueText(static_cast<ESetting>(Row)), *Font, 36.0f * S,
				WithOpacity(bDim ? DimTextColor : TextColor, Opacity), 1);
		}
		if (IsPlayInEditor())
		{
			const float NoteY = Box.Y + (SettingRowTop + static_cast<int32>(ESetting::Count) * SettingRowHeight) * S;
			DrawList.AddText({ TitleRect.X, NoteY, TitleRect.W, 40.0f * S }, "에디터에서는 해상도·전체화면이 적용되지 않습니다.",
				*Font, 26.0f * S, WithOpacity(DimTextColor, Opacity), 0);
		}
	}

	Super::Paint(DrawList, ParentOpacity); // ◀ ▶ 버튼, 돌아가기 버튼
}

// ---------------------------------------------------------------- 메인화면

void UMainMenuWidget::NativeConstruct()
{
	WindowTexture = LoadUITexture("Content/MainMenu/Window.png");
	ShotTexture = LoadUITexture("Content/MainMenu/Shot.png");
	Font = UAssetManager::GetAssetByPath<UFont>(FontPath);

	auto* Canvas = NewObject<UCanvasPanel>(this);

	UMainMenuButton* Start = AddMenuButton(Canvas, "게임 시작", "Content/MainMenu/Icon_Start.png", -1.5f * ButtonSpacing);
	Start->OnClicked = [this]()
	{
		if (QuitAtSeconds > 0.0)
			return;

		// 메인 메뉴 월드가 정리된 뒤에도 짧은 클릭음을 끝까지 재생한다.
		PhotoAudio::PlayOneShot(nullptr, PhotoAudio::EEvent::MenuClick);
		if (UGameInstance* GameInstance = UGameplayStatics::GetGameInstance(GetOwningWorld()))
		{
			GameInstance->SetValue("PlayIntroCinematic", 1.0);
		}
		UGameplayStatics::OpenLevel(GetOwningWorld(), FirstStage);
	};

	UMainMenuButton* Settings = AddMenuButton(Canvas, "설정", "Content/MainMenu/Icon_Settings.png", -0.5f * ButtonSpacing);
	Settings->OnClicked = [this]()
	{
		PhotoAudio::PlayOneShot(GetOwningWorld(), PhotoAudio::EEvent::MenuClick);
		ShowPanel(EPanel::Settings);
	};

	UMainMenuButton* Credits = AddMenuButton(Canvas, "크레딧", "Content/MainMenu/Icon_Credits.png", 0.5f * ButtonSpacing);
	Credits->OnClicked = [this]()
	{
		PhotoAudio::PlayOneShot(GetOwningWorld(), PhotoAudio::EEvent::MenuClick);
		ShowPanel(EPanel::Credits);
	};

	UMainMenuButton* Quit = AddMenuButton(Canvas, "나가기", "Content/MainMenu/Icon_Quit.png", 1.5f * ButtonSpacing);
	Quit->OnClicked = [this]() { QuitAfterMenuClick(GetOwningWorld(), QuitAtSeconds); };

	// 크레딧 패널 안 아래쪽에 놓이는 돌아가기 버튼. 크레딧이 열렸을 때만 보인다.
	BackButton = AddMenuButton(Canvas, "돌아가기", "Content/MainMenu/Icon_Back.png", PanelHeight * 0.5f - 100.0f);
	BackButton->Offsets.X = 60.0f;
	BackButton->OnClicked = [this]()
	{
		PhotoAudio::PlayOneShot(GetOwningWorld(), PhotoAudio::EEvent::MenuClick);
		ShowPanel(EPanel::None);
	};

	// 설정 패널은 메뉴 버튼 자리(화면 폭 MenuAnchorX, 세로 가운데)에 뜬다.
	SettingsPanel = NewObject<USettingsPanel>(Canvas);
	SettingsPanel->Anchors = FVector4(MenuAnchorX, 0.5f, MenuAnchorX, 0.5f);
	SettingsPanel->Offsets = FVector4(0.0f, -PanelHeight * 0.5f, PanelWidth, PanelHeight);
	SettingsPanel->Init(GetOwningWorld(), true);
	SettingsPanel->OnClosed = [this]() { ShowPanel(EPanel::None); };
	Canvas->AddChild(SettingsPanel);

	MenuButtons.Add(Start);
	MenuButtons.Add(Settings);
	MenuButtons.Add(Credits);
	MenuButtons.Add(Quit);
	SetRootWidget(Canvas);
	ShowPanel(EPanel::None);
}

// 클릭음이 출력될 시간을 준 뒤 패키지 게임을 종료한다.
void UMainMenuWidget::NativeTick(float)
{
	if (QuitAtSeconds > 0.0 && FPlatformTime::Seconds() >= QuitAtSeconds)
		QuitGame(GetOwningWorld());
}

UMainMenuButton* UMainMenuWidget::AddMenuButton(UCanvasPanel* Canvas, const FString& Label, const FString& IconPath, float Y)
{
	auto* Button = NewObject<UMainMenuButton>(Canvas);
	Button->Setup(Label, IconPath);
	Button->SetSoundWorld(GetOwningWorld());
	Button->Anchors = FVector4(MenuAnchorX, 0.5f, MenuAnchorX, 0.5f);
	Button->Offsets = FVector4(0.0f, Y, ButtonWidth, ButtonHeight);
	Button->AlignmentY = 0.5f;
	Canvas->AddChild(Button);
	return Button;
}

void UMainMenuWidget::ShowPanel(EPanel InPanel)
{
	Panel = InPanel;
	const auto VisibleIf = [](bool bVisible) { return static_cast<int32>(bVisible ? EUIVisibility::Visible : EUIVisibility::Collapsed); };
	for (UMainMenuButton* Button : MenuButtons)
		Button->Visibility = VisibleIf(Panel == EPanel::None);
	BackButton->Visibility = VisibleIf(Panel == EPanel::Credits);
	SettingsPanel->Visibility = VisibleIf(Panel == EPanel::Settings);
}

void UMainMenuWidget::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;
	const float Opacity = ParentOpacity * RenderOpacity;
	const FUIRect& Screen = CachedRect;
	const float S = CachedScale;

	DrawList.AddRect(Screen, WithOpacity(BackgroundColor, Opacity));

	// 왼쪽 뷰파인더 창: 세로 가운데, 가로는 화면 28% 지점이 중심
	const float Size = WindowSize * S;
	const FUIRect Window{ Screen.X + Screen.W * 0.28f - Size * 0.5f, Screen.Y + (Screen.H - Size) * 0.5f, Size, Size };
	if (WindowTexture)
		DrawList.AddImage(Window, WindowTexture, WithOpacity(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), Opacity));

	const FUIRect Shot{ Window.X + ShotInsetX * S, Window.Y + ShotInsetTop * S, ShotSize * S, ShotSize * S };
	if (ShotTexture)
		DrawList.AddImage(Shot, ShotTexture, WithOpacity(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), Opacity));
	AddCornerBrackets(DrawList, Shot, S, WithOpacity(FLinearColor(1.0f, 1.0f, 1.0f, 0.95f), Opacity));

	if (Font)
	{
		const float TitleTop = Shot.Y + Shot.H + 20.0f * S;
		DrawList.AddText({ Window.X, TitleTop, Window.W, Window.Y + Window.H - TitleTop - 20.0f * S }, "Junglefinder", *Font,
			84.0f * S, WithOpacity(TextColor, Opacity), 1);
	}

	if (Panel == EPanel::Credits)
		PaintCredits(DrawList, Opacity);

	Super::Paint(DrawList, ParentOpacity); // 메뉴 버튼, 돌아가기 버튼, 설정 패널
}

void UMainMenuWidget::PaintCredits(FUIDrawList& DrawList, float Opacity) const
{
	const FUIRect& Screen = CachedRect;
	const float S = CachedScale;
	const FUIRect Box{ Screen.X + Screen.W * MenuAnchorX, Screen.Y + Screen.H * 0.5f - PanelHeight * 0.5f * S,
		PanelWidth * S, PanelHeight * S };
	PaintPanelBox(DrawList, Box, S, Opacity);
	if (!Font)
		return;

	const float PadX = 60.0f * S;
	const FUIRect TitleRect{ Box.X + PadX, Box.Y + 40.0f * S, Box.W - PadX * 2.0f, 90.0f * S };
	DrawList.AddText(TitleRect, "크레딧", *Font, 64.0f * S, WithOpacity(TextColor, Opacity), 0);
	const char* Lines[] = {"Team 9", "김상현  김태훈  김현규  최효석"};
	float Y = TitleRect.Y + TitleRect.H + 30.0f * S;
	for (const char* Line : Lines)
	{
		DrawList.AddText({ TitleRect.X, Y, TitleRect.W, 56.0f * S }, Line, *Font, 34.0f * S, WithOpacity(DimTextColor, Opacity), 0);
		Y += 56.0f * S;
	}
}

// ---------------------------------------------------------------- 일시 정지 메뉴

void UPauseMenuWidget::NativeConstruct()
{
	Font = UAssetManager::GetAssetByPath<UFont>(FontPath);
	Title = GetChapterTitle(GetOwningWorld());
	SprocketTexture = LoadUITexture("Content/MainMenu/FilmSprocket.png");
	LensTexture = LoadUITexture("Content/MainMenu/FilmLens.png");

	auto* Canvas = NewObject<UCanvasPanel>(this);
	const auto AddItem = [this, Canvas](const FString& Label, const char* IconPath, float Y)
	{
		auto* Item = NewObject<UMainMenuButton>(Canvas);
		Item->Setup(Label, IconPath, true);
		Item->SetSoundWorld(GetOwningWorld());
		Item->Anchors = FVector4(0.5f, 0.5f, 0.5f, 0.5f);
		Item->Offsets = FVector4(-PauseItemWidth * 0.5f + 20.0f, Y, PauseItemWidth, PauseItemHeight);
		Item->AlignmentY = 0.5f;
		Canvas->AddChild(Item);
		Items.Add(Item);
		return Item;
	};

	AddItem("계속하기", "Content/MainMenu/Icon_Start.png", -1.5f * PauseItemSpacing)->OnClicked = [this]()
	{
		if (QuitAtSeconds > 0.0)
			return;
		PhotoAudio::PlayOneShot(GetOwningWorld(), PhotoAudio::EEvent::MenuClick);
		// 이 호출이 위젯을 지운다. 지워지는 멤버를 부르지 않게 복사해서 부른다
		if (const auto Resume = OnResume)
			Resume();
	};
	AddItem("설정", "Content/MainMenu/Icon_Settings.png", -0.5f * PauseItemSpacing)->OnClicked = [this]()
	{
		PhotoAudio::PlayOneShot(GetOwningWorld(), PhotoAudio::EEvent::MenuClick);
		ShowSettings(true);
	};
	AddItem("메뉴로 나가기", "Content/MainMenu/Icon_Back.png", 0.5f * PauseItemSpacing)->OnClicked = [this]()
	{
		if (QuitAtSeconds > 0.0)
			return;
		// 씬 전환 중에도 짧은 클릭음을 끝까지 재생한다.
		PhotoAudio::PlayOneShot(nullptr, PhotoAudio::EEvent::MenuClick);
		UGameplayStatics::OpenLevel(GetOwningWorld(), MainMenuMap);
	};
	AddItem("바탕화면으로 나가기", "Content/MainMenu/Icon_Quit.png", 1.5f * PauseItemSpacing)->OnClicked = [this]()
	{ QuitAfterMenuClick(GetOwningWorld(), QuitAtSeconds); };

	SettingsPanel = NewObject<USettingsPanel>(Canvas);
	SettingsPanel->Anchors = FVector4(0.5f, 0.5f, 0.5f, 0.5f);
	SettingsPanel->Offsets = FVector4(0.0f, 0.0f, PanelWidth, PanelHeight);
	SettingsPanel->AlignmentX = 0.5f;
	SettingsPanel->AlignmentY = 0.5f;
	SettingsPanel->Init(GetOwningWorld());
	SettingsPanel->OnClosed = [this]() { ShowSettings(false); };
	Canvas->AddChild(SettingsPanel);

	SetRootWidget(Canvas);
	ShowSettings(false);
}

// 월드가 일시정지 중이어도 클릭음이 출력된 뒤 패키지 게임을 종료한다.
void UPauseMenuWidget::NativeTick(float)
{
	if (QuitAtSeconds > 0.0 && FPlatformTime::Seconds() >= QuitAtSeconds)
		QuitGame(GetOwningWorld());
}

void UPauseMenuWidget::ShowSettings(bool bShow)
{
	const auto VisibleIf = [](bool bVisible) { return static_cast<int32>(bVisible ? EUIVisibility::Visible : EUIVisibility::Collapsed); };
	for (UMainMenuButton* Item : Items)
		Item->Visibility = VisibleIf(!bShow);
	SettingsPanel->Visibility = VisibleIf(bShow);
}

bool UPauseMenuWidget::CloseSubPanel()
{
	if (QuitAtSeconds > 0.0)
		return true;
	if (!SettingsPanel || SettingsPanel->IsCollapsed())
		return false;
	ShowSettings(false);
	return true;
}

void UPauseMenuWidget::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;
	const float Opacity = ParentOpacity * RenderOpacity;
	const FUIRect& Screen = CachedRect;
	const float S = CachedScale;

	DrawList.AddRect(Screen, WithOpacity(ScreenDimColor, Opacity));

	// 가운데 세로 필름 띠. 반투명이라 뒤 게임 화면이 비친다.
	const float StripW = FilmWidth * S;
	const FUIRect Strip{ Screen.X + (Screen.W - StripW) * 0.5f, Screen.Y, StripW, Screen.H };
	DrawList.AddRect(Strip, WithOpacity(FilmColor, Opacity));

	// 구멍이 있는 양쪽 가장자리는 조금 더 어둡게
	const float EdgeW = FilmEdgeWidth * S;
	DrawList.AddRect({ Strip.X, Strip.Y, EdgeW, Strip.H }, WithOpacity(FilmShadeColor, Opacity));
	DrawList.AddRect({ Strip.X + Strip.W - EdgeW, Strip.Y, EdgeW, Strip.H }, WithOpacity(FilmShadeColor, Opacity));

	// 필름 결을 내는 가는 세로줄
	for (float X = Strip.X + EdgeW; X < Strip.X + Strip.W - EdgeW; X += ScanLineStep * S)
		DrawList.AddRect({ X, Strip.Y, std::max(1.0f, S), Strip.H }, WithOpacity(ScanLineColor, Opacity));

	// 가운데 렌즈 원
	if (LensTexture)
	{
		const float Lens = LensSize * S;
		const float CX = Strip.X + Strip.W * 0.5f;
		const float CY = Screen.Y + Screen.H * (0.5f + LensCenterY);
		DrawList.AddImage({ CX - Lens * 0.5f, CY - Lens * 0.5f, Lens, Lens }, LensTexture, WithOpacity(LensColor, Opacity));
	}

	// 양쪽 둥근 구멍
	const float HoleW = SprocketWidth * S;
	const float HoleH = SprocketHeight * S;
	const float Inset = SprocketInset * S;
	for (float Y = Strip.Y + (SprocketStep - SprocketHeight) * 0.5f * S; Y < Strip.Y + Strip.H; Y += SprocketStep * S)
	{
		const FUIRect Left{ Strip.X + Inset, Y, HoleW, HoleH };
		const FUIRect Right{ Strip.X + Strip.W - Inset - HoleW, Y, HoleW, HoleH };
		if (SprocketTexture)
		{
			DrawList.AddImage(Left, SprocketTexture, WithOpacity(SprocketColor, Opacity));
			DrawList.AddImage(Right, SprocketTexture, WithOpacity(SprocketColor, Opacity));
		}
		else
		{
			DrawList.AddRect(Left, WithOpacity(SprocketColor, Opacity));
			DrawList.AddRect(Right, WithOpacity(SprocketColor, Opacity));
		}
	}

	// 오른쪽 구멍 바깥의 바코드 같은 가장자리 표시. 칸마다 정해진 무늬로 켜고 끈다.
	const float CodeW = EdgeCodeWidth * S;
	const float CodeStep = EdgeCodeStep * S;
	const float CodeX = Strip.X + Strip.W - (Inset + CodeW) * 0.5f; // 구멍 바깥 가장자리 가운데
	int32 Index = 0;
	for (float Y = Strip.Y; Y < Strip.Y + Strip.H; Y += CodeStep, ++Index)
	{
		const uint32 Bits = static_cast<uint32>(Index) * 2654435761u;
		if (Index % 10 >= 4 || (Bits >> 13) % 4 == 0) // 10칸마다 4칸짜리 묶음만
			continue;
		const float H = CodeStep * (((Bits >> 7) & 1) ? 0.75f : 0.4f);
		DrawList.AddRect({ CodeX, Y, CodeW, H }, WithOpacity(EdgeCodeColor, Opacity));
	}

	if (Font)
		AddBoldText(DrawList, { Strip.X, Strip.Y + PauseTitleTop * S, Strip.W, 80.0f * S }, Title, *Font, 52.0f * S,
			WithOpacity(TextColor, Opacity), 1, S);

	Super::Paint(DrawList, ParentOpacity); // 항목 버튼, 설정 패널
}

// ---------------------------------------------------------------- 메인화면 컨트롤러

AMainMenuPlayerController::AMainMenuPlayerController()
{
	SetShowMouseCursor(true);
}

void AMainMenuPlayerController::BeginPlay()
{
	Super::BeginPlay();
	// PIE는 기본으로 커서를 게임 화면 가운데에 가둔다. 메뉴는 클릭해야 하므로 캡처를 끈다 (새 월드로 가면 다시 기본값)
	if (FWorldContext* Context = GEngine ? GEngine->GetWorldContextFromWorld(GetWorld()) : nullptr)
		if (Context->GameViewport)
			Context->GameViewport->SetMouseCaptureMode(EMouseCaptureMode::NoCapture);

	Menu = NewObject<UMainMenuWidget>();
	Menu->SetOwningWorld(GetWorld());
	Menu->OnDestroyed = [this]() { Menu = nullptr; };
	Menu->AddToViewport();
	if (!Menu->IsInViewport())
		Menu->Destroy();
	BackgroundMusic.Start(*this, PhotoAudio::ELoop::MenuMusic);
}

void AMainMenuPlayerController::EndPlay()
{
	BackgroundMusic.Stop();
	if (Menu)
		Menu->Destroy();
	Super::EndPlay();
}

AMainMenuGameMode::AMainMenuGameMode()
{
	DefaultPawnClass = nullptr;
	PlayerControllerClass = AMainMenuPlayerController::StaticClass();
}
