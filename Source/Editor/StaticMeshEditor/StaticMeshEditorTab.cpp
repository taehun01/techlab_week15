#include "EnginePCH.h"
#include "StaticMeshEditorTab.h"
#include "StaticMeshEditor.h"
#include "Panels/StaticMeshViewportPanel.h"
#include "Panels/StaticMeshInfoPanel.h"
#include "Panels/StaticMeshDetailsPanel.h"
#include "Panels/StaticMeshSettingsPanel.h"

FStaticMeshEditorTab::FStaticMeshEditorTab(FStaticMeshEditor& InEditor)
    : FDockedAssetEditorTab(InEditor, "StaticMeshDockSpace", "StaticMeshPanelClass"), MeshEditor(InEditor)
{
	RegisterPanel(MakeUnique<FStaticMeshViewportPanel>(InEditor));
	RegisterPanel(MakeUnique<FStaticMeshInfoPanel>(InEditor));
	RegisterPanel(MakeUnique<FStaticMeshDetailsPanel>(InEditor));
	RegisterPanel(MakeUnique<FStaticMeshSettingsPanel>(InEditor));
}

void FStaticMeshEditorTab::BeforeRender()
{
	// 패널이 그려지지 않은 프레임에는 프리뷰 입력을 비운다.
	MeshEditor.SetViewportState(0, 0, {});
}

void FStaticMeshEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{
	ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);
	ImGuiID ViewportId = InDockSpaceId;
	ImGuiID RightId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Right, 0.22f, nullptr, &ViewportId);
	// 오른쪽 패널을 위에서부터 Info 30%, Details 40%, Settings 30%로 배치합니다.
	ImGuiID RemainingId = RightId;
	const ImGuiID InfoId = ImGui::DockBuilderSplitNode(RemainingId, ImGuiDir_Up, 0.30f, nullptr, &RemainingId);
	ImGuiID DetailsId = RemainingId;
	const ImGuiID SettingsId = ImGui::DockBuilderSplitNode(DetailsId, ImGuiDir_Down, 3.0f / 7.0f, nullptr, &DetailsId);

	ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), ViewportId);
	ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), InfoId);
	ImGui::DockBuilderDockWindow(Panels[2]->GetWindowName(), DetailsId);
	ImGui::DockBuilderDockWindow(Panels[3]->GetWindowName(), SettingsId);
	ImGui::DockBuilderFinish(InDockSpaceId);
}

void FStaticMeshEditorTab::AfterRender(bool /*bActive*/, bool /*bAnyPanelRendered*/)
{
	// 입력이 끝난 충돌 편집을 Undo 단계로 확정하고, 닫기 확인 창을 그린다.
	MeshEditor.CommitCollisionEdit();
	MeshEditor.DrawClosePrompt();
}
