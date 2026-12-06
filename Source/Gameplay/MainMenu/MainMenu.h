#pragma once

#include "Engine/GameSettings.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/PhotoPuzzle/PhotoAudio.h"
#include "UI/Button.h"
#include "UI/UserWidget.h"
#include "MainMenu.generated.h"

class UFont;
class UTexture2D;
class UWorld;

UCLASS()
class UMenuSoundButton : public UButton
{
	GENERATED_BODY()

public:
	// 호버음을 재생할 위젯의 월드를 지정한다.
	void SetSoundWorld(UWorld* InWorld) { SoundWorld = InWorld; }
	void OnMouseEnter() override;
	void OnMouseLeave() override;

protected:
	bool bMenuHovered = false;

private:
	UWorld* SoundWorld = nullptr;
};

// 메뉴 항목 버튼. 기본은 메인화면의 둥근 아이콘 버튼이고, bPlain이면 원 없이 흰 아이콘과 라벨만 그린다(일시 정지 메뉴).
// 호버하면 분홍으로 바뀐다.
UCLASS()
class UMainMenuButton : public UMenuSoundButton
{
	GENERATED_BODY()

public:
	void Setup(const FString& InLabel, const FString& IconPath, bool bInPlain = false);

	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;

private:
	FString Label;
	UTexture2D* Icon = nullptr;
	UTexture2D* Circle = nullptr;
	UFont* Font = nullptr;
	bool bPlain = false;
};

// 해상도·전체화면·소리를 바꾸는 설정 패널. 메인화면과 일시 정지 메뉴가 같이 쓴다.
// 패널 상자와 글자는 Paint에서 그리고, ◀ ▶ 버튼과 돌아가기 버튼은 자식 위젯이다. 크기는 GetPanelSize().
UCLASS()
class USettingsPanel : public UCanvasPanel
{
	GENERATED_BODY()

public:
	void Init(UWorld* InWorld, bool bApplySavedVolume = false);
	static FVector2 GetPanelSize();

	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;

	// 돌아가기 버튼을 누르면 불린다. 패널을 숨기는 일은 부른 쪽이 한다.
	std::function<void()> OnClosed;

private:
	enum class ESetting : uint8 { Resolution, Fullscreen, Volume, Count };

	void AddSettingArrows(ESetting Setting);
	void ChangeSetting(ESetting Setting, int32 Direction);
	// 창 크기·전체화면을 지금 창에 적용한다. 에디터 PIE에서는 에디터 창이라 적용하지 않는다.
	void ApplyWindowSettings() const;
	bool IsPlayInEditor() const;
	FString GetSettingValueText(ESetting Setting) const;

	UWorld* World = nullptr;
	FGameUserSettings UserSettings;
	UFont* Font = nullptr;
};

// 메인화면. 왼쪽 뷰파인더 창(정적 스크린샷 + 모서리 브래킷)과 제목은 Paint에서 직접 그리고,
// 오른쪽 메뉴 버튼과 패널만 위젯 트리로 만든다.
UCLASS()
class UMainMenuWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;

protected:
	virtual void NativeConstruct() override;
	virtual void NativeTick(float DeltaTime) override;

private:
	enum class EPanel : uint8 { None, Settings, Credits };

	UMainMenuButton* AddMenuButton(UCanvasPanel* Canvas, const FString& Label, const FString& IconPath, float Y);
	void ShowPanel(EPanel InPanel);
	void PaintCredits(FUIDrawList& DrawList, float Opacity) const;

	EPanel Panel = EPanel::None;
	double QuitAtSeconds = 0.0;
	TArray<UMainMenuButton*> MenuButtons;
	UMainMenuButton* BackButton = nullptr; // 크레딧 패널의 돌아가기
	USettingsPanel* SettingsPanel = nullptr;
	UTexture2D* WindowTexture = nullptr;
	UTexture2D* ShotTexture = nullptr;
	UFont* Font = nullptr;
};

// 스테이지에서 ESC로 여는 일시 정지 메뉴. 가운데 세로 필름 띠 위에 챕터 제목과 항목을 놓는다.
// 월드 정지와 커서 처리는 띄우는 컨트롤러가 한다.
UCLASS()
class UPauseMenuWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	// 설정 패널을 닫거나 게임 종료 대기 중이면 true를 반환한다.
	bool CloseSubPanel();

	// 계속하기 버튼을 누르면 불린다.
	std::function<void()> OnResume;

protected:
	virtual void NativeConstruct() override;
	virtual void NativeTick(float DeltaTime) override;

private:
	void ShowSettings(bool bShow);

	FString Title;
	double QuitAtSeconds = 0.0;
	TArray<UMainMenuButton*> Items;
	USettingsPanel* SettingsPanel = nullptr;
	UFont* Font = nullptr;
	UTexture2D* SprocketTexture = nullptr; // 둥근 필름 구멍 마스크
	UTexture2D* LensTexture = nullptr;     // 가운데 렌즈 원 마스크
};

// 메인화면 컨트롤러. 커서를 보이고 메뉴 위젯을 띄운다.
UCLASS()
class AMainMenuPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AMainMenuPlayerController();

	virtual void BeginPlay() override;
	virtual void EndPlay() override;

private:
	UMainMenuWidget* Menu = nullptr;
	PhotoAudio::FLoop BackgroundMusic;
};

// 메인화면 씬의 GameMode. 움직일 Pawn 없이 메뉴만 띄운다.
UCLASS()
class AMainMenuGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AMainMenuGameMode();
};
