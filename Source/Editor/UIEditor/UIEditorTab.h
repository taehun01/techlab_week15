#pragma once

#include "Editor/AssetEditor/DockedAssetEditorTab.h"

class FUIEditor;

// 도킹, 패널 표시, Window 메뉴는 FDockedAssetEditorTab이 맡고 이 클래스는 배치와 에디터 전용 처리만 한다.
class FUIEditorTab : public FDockedAssetEditorTab
{
public:
	explicit FUIEditorTab(FUIEditor& InEditor);

protected:
	void BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size) override;
	bool DrawFileMenuItems() override;
	void DrawEditMenu() override;
	void DrawExtraMenus() override;
	void DrawMenuBarTail() override;
	void AfterRender(bool bActive, bool bAnyPanelRendered) override;

private:
	FUIEditor& UIEditor;
};
