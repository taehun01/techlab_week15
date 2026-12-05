#pragma once

#include "Engine/GameSettings.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "UI/Button.h"
#include "UI/UserWidget.h"
#include "MainMenu.generated.h"

class UFont;
class UTexture2D;

// 메인화면 오른쪽의 둥근 아이콘 버튼. 원·아이콘·라벨을 직접 그리고, 호버하면 분홍으로 바뀐다.
UCLASS()
class UMainMenuButton : public UButton
{
	GENERATED_BODY()

public:
	void Setup(const FString& InLabel, const FString& IconPath);

	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	virtual void OnMouseEnter() override { bMenuHovered = true; Super::OnMouseEnter(); }
	virtual void OnMouseLeave() override { bMenuHovered = false; Super::OnMouseLeave(); }

private:
	FString Label;
	UTexture2D* Icon = nullptr;
	UTexture2D* Circle = nullptr;
	UFont* Font = nullptr;
	bool bMenuHovered = false;
};

// 메인화면. 왼쪽 뷰파인더 창(정적 스크린샷 + 모서리 브래킷)과 제목은 Paint에서 직접 그리고,
// 오른쪽 메뉴 버튼과 패널의 돌아가기 버튼만 위젯 트리로 만든다.
UCLASS()
class UMainMenuWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;

protected:
	virtual void NativeConstruct() override;

private:
	enum class EPanel : uint8 { None, Settings, Credits };

	enum class ESetting : uint8 { Resolution, Fullscreen, Volume, Count };

	UMainMenuButton* AddMenuButton(UCanvasPanel* Canvas, const FString& Label, const FString& IconPath, float Y);
	// 설정 패널 한 줄의 ◀ ▶ 버튼
	void AddSettingArrows(UCanvasPanel* Canvas, ESetting Setting);
	void ChangeSetting(ESetting Setting, int32 Direction);
	// 창 크기·전체화면을 지금 창에 적용한다. 에디터 PIE에서는 에디터 창이라 적용하지 않는다.
	void ApplyWindowSettings() const;
	bool IsPlayInEditor() const;
	FString GetSettingValueText(ESetting Setting) const;
	void ShowPanel(EPanel InPanel);
	void PaintPanel(FUIDrawList& DrawList, float Opacity) const;

	EPanel Panel = EPanel::None;
	FGameUserSettings UserSettings;
	TArray<UButton*> SettingArrows;
	TArray<UMainMenuButton*> MenuButtons;
	UMainMenuButton* BackButton = nullptr;
	UTexture2D* WindowTexture = nullptr;
	UTexture2D* ShotTexture = nullptr;
	UFont* Font = nullptr;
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
};

// 메인화면 씬의 GameMode. 움직일 Pawn 없이 메뉴만 띄운다.
UCLASS()
class AMainMenuGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AMainMenuGameMode();
};
