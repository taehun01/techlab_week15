#include "EnginePCH.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "SkeletalMeshEditorTab.h"
#include "SkeletalMeshEditor.h"
#include "Panels/SkeletalMeshViewportPanel.h"
#include "Panels/SkeletalMeshInfoPanel.h"
#include "Panels/SkeletalMeshDetailsPanel.h"
#include "Panels/BoneHierarchyPanel.h"
#include "Panels/SkeletalMeshEditorPanel.h"
#include "Editor/AnimSequenceEditor/Panels/AnimBrowserPanels.h"

namespace
{
	// 스켈레탈 메시 뷰어에서 이 메시용 애니메이션(.anim.bin)을 검색·조회하고 더블클릭으로 여는 패널
	class FSkeletalMeshAssetBrowserPanel final : public FSkeletalMeshEditorPanel
	{
	public:
		explicit FSkeletalMeshAssetBrowserPanel(FSkeletalMeshEditor& InEditor)
		    : FSkeletalMeshEditorPanel(InEditor, "Asset Browser")
		{
		}

	protected:
		void DrawContent() override
		{
			FString OpenedPath;
			if (BrowserView.Draw(Editor.GetAssetPath(), FString(), false, OpenedPath))
			{
				Editor.OpenAnimationAsset(OpenedPath);
			}
		}

	private:
		FAnimAssetBrowserView BrowserView;
	};
}

FSkeletalMeshEditorTab::FSkeletalMeshEditorTab(FSkeletalMeshEditor& InEditor)
    : FDockedAssetEditorTab(InEditor, "SkeletalMeshDockSpace", "SkeletalMeshPanelClass"), MeshEditor(InEditor)
{
	RegisterPanel(MakeUnique<FSkeletalMeshViewportPanel>(InEditor));
	RegisterPanel(MakeUnique<FSkeletalMeshInfoPanel>(InEditor));
	RegisterPanel(MakeUnique<FBoneHierarchyPanel>(InEditor));
	RegisterPanel(MakeUnique<FSkeletalMeshDetailsPanel>(InEditor));
	RegisterPanel(MakeUnique<FSkeletalMeshAssetBrowserPanel>(InEditor));
}

void FSkeletalMeshEditorTab::BeforeRender()
{
	// 패널이 그려지지 않은 프레임에는 프리뷰 입력을 비운다.
	MeshEditor.SetViewportState(0, 0, {});
}

bool FSkeletalMeshEditorTab::DrawFileMenuItems()
{
	if (ImGui::MenuItem("Save", "Ctrl+S", false, MeshEditor.IsDirty() && !MeshEditor.IsClothPainting()))
		MeshEditor.Save();
	if (ImGui::MenuItem("Revert to Saved", nullptr, false, MeshEditor.IsDirty()))
		MeshEditor.RevertToSaved();
	return true;
}

void FSkeletalMeshEditorTab::DrawEditMenu()
{
	if (EditorStyle::BeginMenuBarMenu("Edit"))
	{
		if (ImGui::MenuItem("Undo", "Ctrl+Z", false, MeshEditor.CanUndoEdit(false)))
		{
			MeshEditor.UndoEdit(false);
		}
		if (ImGui::MenuItem("Redo", "Ctrl+Y", false, MeshEditor.CanUndoEdit(true)))
		{
			MeshEditor.UndoEdit(true);
		}
		ImGui::EndMenu();
	}

}

void FSkeletalMeshEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{
	ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);
	ImGuiID ViewportId = InDockSpaceId;
	const ImGuiID HierarchyId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Left, 0.18f, nullptr, &ViewportId);
	ImGuiID RightId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Right, 0.22f, nullptr, &ViewportId);
	// 오른쪽 패널을 위에서부터 Info, Details, Asset Browser 순서로 배치합니다.
	ImGuiID RemainingId = RightId;
	const ImGuiID InfoId = ImGui::DockBuilderSplitNode(RemainingId, ImGuiDir_Up, 0.22f, nullptr, &RemainingId);
	ImGuiID DetailsId = RemainingId;
	const ImGuiID BrowserId = ImGui::DockBuilderSplitNode(DetailsId, ImGuiDir_Down, 0.45f, nullptr, &DetailsId);

	ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), ViewportId);
	ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), InfoId);
	ImGui::DockBuilderDockWindow(Panels[2]->GetWindowName(), HierarchyId);
	ImGui::DockBuilderDockWindow(Panels[3]->GetWindowName(), DetailsId);
	ImGui::DockBuilderDockWindow(Panels[4]->GetWindowName(), BrowserId);
	ImGui::DockBuilderFinish(InDockSpaceId);
}

void FSkeletalMeshEditorTab::AfterRender(bool bActive, bool /*bAnyPanelRendered*/)
{
	MeshEditor.CommitBonePoseUndo(MeshEditor.IsGizmoDragging() || ImGui::IsAnyItemActive());

	const ImGuiIO& IO = ImGui::GetIO();
	const bool bTabFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows | ImGuiFocusedFlags_DockHierarchy) ||
	                         HasFocusedSubWindow();
	if (bActive && bTabFocused && IO.KeyCtrl && !IO.WantTextInput)
	{
		if (ImGui::IsKeyPressed(ImGuiKey_S, false) && MeshEditor.IsDirty() && !MeshEditor.IsClothPainting())
			MeshEditor.Save();
		else if (ImGui::IsKeyPressed(ImGuiKey_Z, false))
		{
			MeshEditor.UndoEdit(IO.KeyShift);
		}
		else if (ImGui::IsKeyPressed(ImGuiKey_Y, false))
		{
			MeshEditor.UndoEdit(true);
		}
	}
}
