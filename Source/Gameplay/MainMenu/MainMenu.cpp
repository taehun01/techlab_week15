#include "EnginePCH.h"
#include "Gameplay/MainMenu/MainMenu.h"

#include "Asset/AssetManager.h"
#include "Engine/GameplayStatics.h"
#include "Engine/World.h"
#include "Text/Font.h"
#include "UI/PanelWidget.h"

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
	const char* FirstStage = "VF_01_AharonStudio";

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

void UMainMenuButton::Setup(const FString& InLabel, const FString& IconPath)
{
	Label = InLabel;
	Icon = LoadUITexture(IconPath.c_str());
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
		DrawList.AddText({ TextX, R.Y, R.X + R.W - TextX, R.H }, Label, *Font, 62.0f * S,
			WithOpacity(bMenuHovered ? HighlightColor : TextColor, Opacity), 0);
	}
}

void UMainMenuWidget::NativeConstruct()
{
	WindowTexture = LoadUITexture("Content/MainMenu/Window.png");
	ShotTexture = LoadUITexture("Content/MainMenu/Shot.png");
	Font = UAssetManager::GetAssetByPath<UFont>(FontPath);

	auto* Canvas = NewObject<UCanvasPanel>(this);

	UMainMenuButton* Start = AddMenuButton(Canvas, "게임 시작", "Content/MainMenu/Icon_Start.png", -1.5f * ButtonSpacing);
	Start->OnClicked = [this]() { UGameplayStatics::OpenLevel(GetOwningWorld(), FirstStage); };

	UMainMenuButton* Settings = AddMenuButton(Canvas, "설정", "Content/MainMenu/Icon_Settings.png", -0.5f * ButtonSpacing);
	Settings->OnClicked = [this]() { ShowPanel(EPanel::Settings); };

	UMainMenuButton* Credits = AddMenuButton(Canvas, "크레딧", "Content/MainMenu/Icon_Credits.png", 0.5f * ButtonSpacing);
	Credits->OnClicked = [this]() { ShowPanel(EPanel::Credits); };

	UMainMenuButton* Quit = AddMenuButton(Canvas, "나가기", "Content/MainMenu/Icon_Quit.png", 1.5f * ButtonSpacing);
	Quit->OnClicked = [this]()
	{
		// 에디터 PIE에서 PostQuitMessage를 부르면 에디터가 닫히므로 패키지 게임에서만 끈다.
		UWorld* World = GetOwningWorld();
		if (World && World->GetWorldType() == EWorldType::PIE)
		{
			KRS_LOG(Info, "[MainMenu] 나가기: PIE에서는 종료하지 않습니다.");
			return;
		}
		PostQuitMessage(0);
	};

	// 패널 안 아래쪽에 놓이는 돌아가기 버튼. 패널이 열렸을 때만 보인다.
	BackButton = AddMenuButton(Canvas, "돌아가기", "Content/MainMenu/Icon_Back.png", PanelHeight * 0.5f - 100.0f);
	BackButton->Offsets.X = 60.0f;
	BackButton->OnClicked = [this]() { ShowPanel(EPanel::None); };

	MenuButtons.Add(Start);
	MenuButtons.Add(Settings);
	MenuButtons.Add(Credits);
	MenuButtons.Add(Quit);
	SetRootWidget(Canvas);
	ShowPanel(EPanel::None);
}

UMainMenuButton* UMainMenuWidget::AddMenuButton(UCanvasPanel* Canvas, const FString& Label, const FString& IconPath, float Y)
{
	auto* Button = NewObject<UMainMenuButton>(Canvas);
	Button->Setup(Label, IconPath);
	Button->Anchors = FVector4(MenuAnchorX, 0.5f, MenuAnchorX, 0.5f);
	Button->Offsets = FVector4(0.0f, Y, ButtonWidth, ButtonHeight);
	Button->AlignmentY = 0.5f;
	Canvas->AddChild(Button);
	return Button;
}

void UMainMenuWidget::ShowPanel(EPanel InPanel)
{
	Panel = InPanel;
	const int32 MenuVisibility = static_cast<int32>(Panel == EPanel::None ? EUIVisibility::Visible : EUIVisibility::Collapsed);
	for (UMainMenuButton* Button : MenuButtons)
		Button->Visibility = MenuVisibility;
	BackButton->Visibility = static_cast<int32>(Panel == EPanel::None ? EUIVisibility::Collapsed : EUIVisibility::Visible);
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

	if (Panel != EPanel::None)
		PaintPanel(DrawList, Opacity);

	Super::Paint(DrawList, ParentOpacity); // 메뉴·돌아가기 버튼
}

void UMainMenuWidget::PaintPanel(FUIDrawList& DrawList, float Opacity) const
{
	const FUIRect& Screen = CachedRect;
	const float S = CachedScale;
	const FUIRect Box{ Screen.X + Screen.W * MenuAnchorX, Screen.Y + Screen.H * 0.5f - PanelHeight * 0.5f * S,
		PanelWidth * S, PanelHeight * S };
	DrawList.AddRect(Box, WithOpacity(PanelColor, Opacity));
	DrawList.AddRect({ Box.X, Box.Y, Box.W, 6.0f * S }, WithOpacity(HighlightColor, Opacity));
	if (!Font)
		return;

	const float PadX = 60.0f * S;
	const FUIRect TitleRect{ Box.X + PadX, Box.Y + 40.0f * S, Box.W - PadX * 2.0f, 90.0f * S };
	TArray<FString> Lines;
	if (Panel == EPanel::Settings)
	{
		DrawList.AddText(TitleRect, "설정", *Font, 64.0f * S, WithOpacity(TextColor, Opacity), 0);
		Lines.Add("지금은 바꿀 수 있는 설정이 없습니다.");
	}
	else
	{
		DrawList.AddText(TitleRect, "크레딧", *Font, 64.0f * S, WithOpacity(TextColor, Opacity), 0);
		Lines.Add("Junglefinder");
		Lines.Add("자체 제작 Kurisu 엔진으로 만든 게임잼 작품");
		Lines.Add("원작 Viewfinder를 참고한 모작입니다.");
	}

	float Y = TitleRect.Y + TitleRect.H + 30.0f * S;
	for (const FString& Line : Lines)
	{
		DrawList.AddText({ TitleRect.X, Y, TitleRect.W, 56.0f * S }, Line, *Font, 34.0f * S, WithOpacity(DimTextColor, Opacity), 0);
		Y += 56.0f * S;
	}
}

AMainMenuPlayerController::AMainMenuPlayerController()
{
	SetShowMouseCursor(true);
}

void AMainMenuPlayerController::BeginPlay()
{
	Super::BeginPlay();
	Menu = NewObject<UMainMenuWidget>();
	Menu->SetOwningWorld(GetWorld());
	Menu->OnDestroyed = [this]() { Menu = nullptr; };
	Menu->AddToViewport();
	if (!Menu->IsInViewport())
		Menu->Destroy();
}

void AMainMenuPlayerController::EndPlay()
{
	if (Menu)
		Menu->Destroy();
	Super::EndPlay();
}

AMainMenuGameMode::AMainMenuGameMode()
{
	DefaultPawnClass = nullptr;
	PlayerControllerClass = AMainMenuPlayerController::StaticClass();
}
