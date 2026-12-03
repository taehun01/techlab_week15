#pragma once

#include "Editor/AssetEditor/DockedAssetEditorTab.h"

class FMaterialEditor;

// 도킹, 패널 표시, Window 메뉴는 FDockedAssetEditorTab이 맡고 이 클래스는 배치와 에디터 전용 처리만 한다.
class FMaterialEditorTab : public FDockedAssetEditorTab
{
public:
	explicit FMaterialEditorTab(FMaterialEditor& InEditor);

protected:
	void BeforeRender() override;
	void BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size) override;
	bool DrawFileMenuItems() override;
	void AfterRender(bool bActive, bool bAnyPanelRendered) override;

private:
	void DrawUnsavedPromptModal();

	FMaterialEditor& MaterialEditor;
};
