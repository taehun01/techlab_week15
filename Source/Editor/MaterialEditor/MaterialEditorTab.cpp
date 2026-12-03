#include "EnginePCH.h"
#include "MaterialEditorTab.h"
#include "MaterialEditor.h"
#include "Panels/MaterialViewportPanel.h"
#include "Panels/MaterialDetailsPanel.h"
#include "imgui_internal.h"

FMaterialEditorTab::FMaterialEditorTab(FMaterialEditor& InEditor)
    : FDockedAssetEditorTab(InEditor, "MaterialDockSpace", "MaterialPanelClass"), MaterialEditor(InEditor)
{
	RegisterPanel(MakeUnique<FMaterialViewportPanel>(InEditor));
	RegisterPanel(MakeUnique<FMaterialDetailsPanel>(InEditor));
}

void FMaterialEditorTab::BeforeRender()
{
	// 패널이 그려지지 않은 프레임에는 프리뷰 입력을 비운다.
	MaterialEditor.SetViewportState(0, 0, {});
}

bool FMaterialEditorTab::DrawFileMenuItems()
{
	if (ImGui::MenuItem("Save", "Ctrl+S"))
	{
		MaterialEditor.Save();
	}
	return true;
}

void FMaterialEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{
	ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);

	ImGuiID ViewportId = InDockSpaceId;
	const ImGuiID DetailsId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Right, 0.36f, nullptr, &ViewportId);

	ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), ViewportId);
	ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), DetailsId);
	ImGui::DockBuilderFinish(InDockSpaceId);
}

void FMaterialEditorTab::DrawUnsavedPromptModal()
{
	const FString PopupId = "Unsaved Material Changes###MatUnsaved_" + MaterialEditor.GetAssetPath();
	if (MaterialEditor.ConsumeUnsavedPromptRequest())
	{
		ImGui::OpenPopup(PopupId.c_str());
	}

	if (ImGui::BeginPopupModal(PopupId.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::Text("Material '%s' has unsaved changes.", MaterialEditor.GetAssetPath().c_str());
		ImGui::TextUnformatted("Do you want to save before closing?");
		ImGui::Spacing();

		if (ImGui::Button("Save", ImVec2(90.0f, 0.0f)))
		{
			if (MaterialEditor.Save())
			{
				MaterialEditor.CloseWithoutPrompt();
				ImGui::CloseCurrentPopup();
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Don't Save", ImVec2(90.0f, 0.0f)))
		{
			MaterialEditor.CloseWithoutPrompt();
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f)))
		{
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}

void FMaterialEditorTab::AfterRender(bool bActive, bool /*bAnyPanelRendered*/)
{
	if (bActive && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false))
	{
		MaterialEditor.Save();
	}
	DrawUnsavedPromptModal();
}
