#include "EnginePCH.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/UIEditor/UIEditorTab.h"
#include "Editor/UIEditor/UIEditor.h"
#include "Editor/UIEditor/Panels/UIEditorPanels.h"

#include "UI/UserWidget.h"
#include "UObject/UObjectHash.h"

#include <format>

namespace
{
	// BuildDefaultLayout이 쓰는 패널 순서
	enum EUIEditorPanelIndex
	{
		Panel_Canvas,
		Panel_Palette,
		Panel_Hierarchy,
		Panel_Details
	};
}

FUIEditorTab::FUIEditorTab(FUIEditor& InEditor)
    : FDockedAssetEditorTab(InEditor, "UIEditorDockSpace", "UIEditorPanelClass"), UIEditor(InEditor)
{
	RegisterPanel(MakeUnique<FUICanvasPanel>(InEditor));    // Panel_Canvas
	RegisterPanel(MakeUnique<FUIPalettePanel>(InEditor));   // Panel_Palette
	RegisterPanel(MakeUnique<FUIHierarchyPanel>(InEditor)); // Panel_Hierarchy
	RegisterPanel(MakeUnique<FUIDetailsPanel>(InEditor));   // Panel_Details
}

bool FUIEditorTab::DrawFileMenuItems()
{
	if (ImGui::MenuItem("Save", "Ctrl+S"))
		UIEditor.Save();
	return true;
}

void FUIEditorTab::DrawEditMenu()
{
	if (EditorStyle::BeginMenuBarMenu("Edit"))
	{
		if (ImGui::MenuItem("Undo", "Ctrl+Z", false, UIEditor.CanUndo()))
			UIEditor.Undo();
		if (ImGui::MenuItem("Redo", "Ctrl+Y", false, UIEditor.CanRedo()))
			UIEditor.Redo();
		ImGui::Separator();
		if (ImGui::MenuItem("Delete", "Del", false, UIEditor.GetSelected() && UIEditor.GetSelected() != UIEditor.GetRoot()))
			UIEditor.DeleteSelected();
		ImGui::EndMenu();
	}

}

void FUIEditorTab::DrawExtraMenus()
{
	// 앵커가 맞는지 다른 비율에서 확인한다.
	static const FVector2 Sizes[] = {{1920, 1080}, {1280, 720}, {2560, 1080}, {1080, 1920}};
	const FVector2& PreviewSize = UIEditor.GetPreviewSize();
	const FString SizeLabel = std::format("{}x{}###PreviewSize", (int)PreviewSize.X, (int)PreviewSize.Y);
	if (EditorStyle::BeginMenuBarMenu(SizeLabel.c_str()))
	{
		for (const FVector2& Size : Sizes)
			if (ImGui::MenuItem(std::format("{}x{}", (int)Size.X, (int)Size.Y).c_str()))
				UIEditor.SetPreviewSize(Size);
		ImGui::EndMenu();
	}

	// 이 에셋으로 만들 C++ 클래스 (UUserWidget 자손)
	if (EditorStyle::BeginMenuBarMenu(("Parent: " + UIEditor.GetParentClassName() + "###ParentClass").c_str()))
	{
		TArray<UClass*> Classes;
		GetDerivedClasses(UUserWidget::StaticClass(), Classes);
		Classes.Add(UUserWidget::StaticClass());
		for (UClass* Class : Classes)
			if (ImGui::MenuItem(Class->Name.c_str(), nullptr, Class->Name == UIEditor.GetParentClassName()))
				UIEditor.SetParentClassName(Class->Name);
		ImGui::EndMenu();
	}

}

void FUIEditorTab::DrawMenuBarTail()
{
	ImGui::TextDisabled("%s%s", UIEditor.GetFilePath().c_str(), UIEditor.IsDirty() ? " *" : "");
}

void FUIEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{
	ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);

	// 왼쪽에 Palette(위)와 Hierarchy(아래), 가운데 Canvas, 오른쪽에 Details를 둔다.
	ImGuiID CanvasId = InDockSpaceId;
	ImGuiID LeftId = ImGui::DockBuilderSplitNode(CanvasId, ImGuiDir_Left, 0.16f, nullptr, &CanvasId);
	const ImGuiID DetailsId = ImGui::DockBuilderSplitNode(CanvasId, ImGuiDir_Right, 0.24f, nullptr, &CanvasId);
	const ImGuiID PaletteId = ImGui::DockBuilderSplitNode(LeftId, ImGuiDir_Up, 0.35f, nullptr, &LeftId);

	ImGui::DockBuilderDockWindow(Panels[Panel_Canvas]->GetWindowName(), CanvasId);
	ImGui::DockBuilderDockWindow(Panels[Panel_Palette]->GetWindowName(), PaletteId);
	ImGui::DockBuilderDockWindow(Panels[Panel_Hierarchy]->GetWindowName(), LeftId);
	ImGui::DockBuilderDockWindow(Panels[Panel_Details]->GetWindowName(), DetailsId);
	ImGui::DockBuilderFinish(InDockSpaceId);
}

void FUIEditorTab::AfterRender(bool /*bActive*/, bool bAnyPanelRendered)
{
	if (bAnyPanelRendered)
	{
		// 트리를 순회하는 도중에는 바꾸지 않고, 패널을 모두 그린 뒤 옮긴다.
		UIEditor.FlushPendingReparent();
		UIEditor.CommitUndoIfChanged();
	}
}
