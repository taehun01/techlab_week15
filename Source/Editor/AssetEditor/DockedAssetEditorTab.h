#pragma once

#include "AssetEditorTab.h"
#include "AssetEditorPanel.h"
#include "Containers/Array.h"
#include "Editor/EditorUI/BottomDrawerBar.h"

class FDockedAssetEditorTab : public FAssetEditorTab
{
public:
	FDockedAssetEditorTab(FAssetEditor& InEditor, const char* DockSpaceName, const char* PanelClassName);

	void DrawMenuBar() override;
	bool HasFocusedSubWindow() const override { return BottomBar.IsFocused() || EditorDock::HasFocusedPanel(Panels); }
	void OnRender(bool bActive) override;
	void ResetLayout() override
	{
		EditorDock::ReopenPanels(Panels);
		bLayoutInitialized = false;
	}

	void SetBottomDrawerPanels(FContentDrawerPanel* InContentDrawer, FOutputLogPanel* InOutputLog);

protected:
	void RegisterPanel(TUniquePtr<FAssetEditorPanelBase> Panel);
	virtual void BeforeRender()
	{
	}
	virtual void DrawToolbar() {}
	virtual void BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size) = 0;
	// File 메뉴의 Close Editor 위에 들어갈 항목(Save 등). 항목을 그렸으면 true를 돌려 구분선을 넣는다.
	virtual bool DrawFileMenuItems() { return false; }
	// Undo/Redo가 있는 에디터만 Edit 메뉴를 그린다.
	virtual void DrawEditMenu() {}
	// Edit와 Window 사이에 들어갈 에디터 전용 메뉴 (UE FAssetEditorToolkit의 메뉴 확장 자리).
	virtual void DrawExtraMenus() {}
	// Window 메뉴 뒤, 메뉴 바 오른쪽에 그릴 내용 (경로 표시 등).
	virtual void DrawMenuBarTail() {}
	// 패널을 모두 그린 뒤 매 프레임 불린다. 단축키, Undo 확정, 모달 창처럼 패널 밖의 처리를 한다.
	// bAnyPanelRendered: 이번 프레임에 그려진 패널이 하나라도 있었는지.
	virtual void AfterRender(bool bActive, bool bAnyPanelRendered) {}

	TArray<TUniquePtr<FAssetEditorPanelBase>> Panels;

private:
	FAssetEditor& Editor;
	ImGuiID DockSpaceId = 0;
	ImGuiID PanelClassId = 0;
	FBottomDrawerBar BottomBar;
	bool bLayoutInitialized = false;
};
