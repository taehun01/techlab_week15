#include "EnginePCH.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/Viewports/ViewportsPanel.h"
#include "Editor/Viewports/ViewportToolbarWidgets.h"
#include "Editor/Gizmo/Gizmo.h"
#include "Editor/Settings/EditorSettings.h"
#include "Engine/World.h"
#include "Engine/Level.h"
#include "Camera/CameraActor.h"
#include "GameFramework/Actor/StaticMeshActor.h"
#include "GameFramework/Actor/SkeletalMeshActor.h"
#include "GameFramework/Actor/TextRenderActor.h"
#include "GameFramework/Actor/ParticleSystemActor.h"
#include "GameFramework/Actor/ExponentialHeightFogActor.h"
#include "GameFramework/Actor/SkySphereActor.h"
#include "GameFramework/Actor/DirectionalLightActor.h"
#include "GameFramework/Actor/PointLightActor.h"
#include "GameFramework/Actor/SpotLightActor.h"
#include "GameFramework/Actor/AmbientLightActor.h"
#include "GameFramework/Actor/DecalActor.h"
#include "GameFramework/Character.h"
#include "UObject/UObjectHash.h"
#include "GameFramework/Actor/LevelTransitionTrigger.h"
#include "GameFramework/Actor/PortalActor.h"
#include "GameFramework/WheeledVehicle.h"
#include "GameFramework/PlayerStart.h"
#include "Core/StatOverlay.h"
#include "Core/Stats/LightweightStats.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "Components/SceneComponent.h"
#include "Core/EngineLog.h"
#include <cassert>

namespace
{
	// ELevelViewportType 순서와 같다.
	const char* ProjectionLabels[] = {"Perspective", "Top", "Front", "Right", "Bottom", "Left", "Back"};
	const char* ProjectionIcons[] = {"ViewPerspective", "ViewTop", "ViewFront", "ViewRight", "ViewBottom", "ViewLeft", "ViewBack"};
	static_assert(IM_ARRAYSIZE(ProjectionLabels) == static_cast<int>(ELevelViewportType::Count));

	// EViewportMode 순서와 같다. Solid는 UE 이름인 Lit으로 보여 준다.
	const char* ViewModeLabels[] = {"Lit", "Wireframe", "Scene Depth", "World Normal", "Light Culling", "Cascade", "Unlit"};
	const char* ViewModeIcons[] = {"Lit", "Wireframe", "BufferVisualization", "BufferVisualization", "LightCulling", "Cascade", "Unlit"};
	static_assert(IM_ARRAYSIZE(ViewModeLabels) == static_cast<int>(EViewportMode::Count));

	// ELayoutMode 순서와 같다.
	const char* LayoutIcons[] = {"Layout1Pane", "Layout4Panes", "Layout2Panes", "Layout2PanesStacked",
	                             "Layout3PanesLeft", "Layout3PanesRight", "Layout3PanesTop", "Layout3PanesBottom",
	                             "Layout4PanesLeft", "Layout4PanesRight", "Layout4PanesTop", "Layout4PanesBottom"};
	const char* LayoutTooltips[] = {"One pane", "Four panes 2x2", "Two panes (side by side)", "Two panes (stacked)",
	                                "Three panes (left)", "Three panes (right)", "Three panes (top)", "Three panes (bottom)",
	                                "Four panes (left)", "Four panes (right)", "Four panes (top)", "Four panes (bottom)"};
	static_assert(IM_ARRAYSIZE(LayoutIcons) == static_cast<int>(ELayoutMode::Count));

	// 메뉴의 ELevelViewportType 표시 순서 (UE: 원근 → 상단, 하단, 왼쪽, 오른쪽, 정면, 후면)
	const ELevelViewportType OrthoOrder[] = {ELevelViewportType::Top, ELevelViewportType::Bottom,
	                                         ELevelViewportType::Left, ELevelViewportType::Right, ELevelViewportType::Front, ELevelViewportType::Back};
}

void FViewportsPanel::DrawViewportToolbar(int32 ViewIndex)
{
	FEditorViewportClient* Client = GetViewportClient(ViewIndex);
	if (!Client || !Client->IsActive())
		return;
	const auto& Rect = Client->GetRect();
	if (Rect.Width < 100.0f || Rect.Height < 40.0f)
		return;

	// 왼쪽은 기즈모와 스폰, 오른쪽은 UE처럼 투영·카메라 속도·뷰 모드·표시·레이아웃 드롭다운을 둔다.
	// Layout: ⋮ 버튼(레이아웃 프리셋 메뉴), LayoutToggle: UE의 쿼드/싱글 전환 버튼
	// Add와 그리드 스냅은 UE처럼 레벨 에디터 메인 툴바에 있다.
	enum EItem
	{
		Select,
		Move,
		Rotate,
		Scale,
		Space,
		Projection,
		Speed,
		ViewMode,
		Show,
		Render,
		Layout,
		LayoutToggle,
		ItemCount
	};
	// 왼쪽 묶음은 왼쪽 정렬, 오른쪽 묶음은 UE처럼 오른쪽 정렬한다.
	const EItem LeftItems[] = {Select, Move, Rotate, Scale, Space};
	const EItem RightItems[] = {Projection, Speed, ViewMode, Show, Render, Layout, LayoutToggle};
	const char* PopupIds[ItemCount]{};
	PopupIds[Projection] = "Projection";
	PopupIds[Speed] = "CameraSpeed";
	PopupIds[ViewMode] = "ViewMode";
	PopupIds[Show] = "Show";
	PopupIds[Render] = "Render";
	PopupIds[Layout] = "Layout";
	EditorStyle::FPopupAnchor PopupAnchors[ItemCount]{};

	const bool bGameView = GameViewportClient && ViewIndex == GameViewportIndex;
	const int ProjectionIndex = std::clamp(static_cast<int>(Client->GetViewportType()), 0, static_cast<int>(ELevelViewportType::Count) - 1);
	const int ModeIndex = std::clamp(static_cast<int>(Client->GetViewportMode()), 0, static_cast<int>(EViewportMode::Count) - 1);

	char SpeedLabel[32];
	std::snprintf(SpeedLabel, sizeof(SpeedLabel), "%.2f", EditorSettings ? EditorSettings->GetSettings().CameraSpeed : 1.0f);

	// 항목별 내용. 아이콘이 있으면 UE식 드롭다운 버튼, 없으면 기존 텍스트 버튼이다.
	// Glyph가 있으면 아이콘 파일 대신 선으로 직접 그린다 (⋮, 田, □, 선택 커서).
	enum class EGlyph : uint8
	{
		None,
		Kebab,
		Quad,
		Single,
		SelectCursor
	};
	struct FItemDesc
	{
		const char* Label = nullptr;
		const char* Icon = nullptr;
		bool bChevron = false;
		const char* Tooltip = nullptr;
		EGlyph Glyph = EGlyph::None;
	};
	FItemDesc Items[ItemCount];
	Items[Select] = {nullptr, nullptr, false, "Select objects (Q)", EGlyph::SelectCursor};
	Items[Move] = {nullptr, "TransformMove", false, "Select and translate objects (W)\nSpace: cycle Move / Rotate / Scale"};
	Items[Rotate] = {nullptr, "TransformRotate", false, "Select and rotate objects (E)\nSpace: cycle Move / Rotate / Scale"};
	Items[Scale] = {nullptr, "TransformScale", false, "Select and scale objects (R)\nSpace: cycle Move / Rotate / Scale"};
	// UE처럼 스케일은 항상 로컬 축이라 그동안은 Local로 고정해 보여 주고 버튼을 막는다. 고른 공간은 그대로 기억한다.
	const bool bScaleMode = Gizmo && Gizmo->GetMode() == EGizmoMode::Scale;
	const bool bWorldSpace = Gizmo && Gizmo->GetSpace() == EGizmoSpace::World && !bScaleMode;
	Items[Space] = {nullptr, bWorldSpace ? "SpaceWorld" : "SpaceLocal", false,
	                bScaleMode ? "Scaling always uses local space" : (bWorldSpace ? "World space (click for local)" : "Local space (click for world)")};
	Items[Projection] = {ProjectionLabels[ProjectionIndex], ProjectionIcons[ProjectionIndex], true, "Viewport type and camera"};
	Items[Speed] = {SpeedLabel, "CameraSpeed", true, "Camera speed"};
	Items[ViewMode] = {ViewModeLabels[ModeIndex], ViewModeIcons[ModeIndex], true, "View mode"};
	Items[Show] = {nullptr, "Show", true, "Show flags and viewport stats"};
	Items[Render] = {nullptr, "Settings", true, "Render settings"}; // UE 뷰포트처럼 톱니 아이콘
	Items[Layout] = {nullptr, nullptr, false, "Viewport layouts", EGlyph::Kebab};
	// 누르면 바뀔 모양을 보여 준다: 싱글이면 田(쿼드로), 여러 패널이면 □(이 뷰만 크게).
	const bool bSingleLayout = CurrentLayoutMode == ELayoutMode::Single;
	Items[LayoutToggle] = {nullptr, nullptr, false,
	                       bSingleLayout ? "Restore multi-pane layout" : "Maximize this viewport",
	                       bSingleLayout ? EGlyph::Quad : EGlyph::Single};

	float ButtonWidths[ItemCount]{};
	for (int Item = 0; Item < ItemCount; ++Item)
	{
		const FItemDesc& Desc = Items[Item];
		if (Desc.Glyph == EGlyph::Kebab)
			ButtonWidths[Item] = EditorStyle::Scale(16.0f);
		else if (Desc.Glyph != EGlyph::None)
			ButtonWidths[Item] = ImGui::GetFrameHeight();
		else
			ButtonWidths[Item] = Desc.Icon
			                         ? ViewportToolbarWidgets::IconButtonWidth(Desc.Label, Desc.bChevron)
			                         : ImGui::CalcTextSize(Desc.Label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
	}

	const float Width = std::max(1.0f, Rect.Width);
	const float Gap = EditorStyle::Scale(4.0f);
	const float Padding = EditorStyle::Scale(4.0f);
	const float Avail = std::max(1.0f, Width - Padding * 2.0f);

	// 항목마다 줄과 x 위치를 정한다. 묶음 안에서만 줄바꿈하고, 오른쪽 묶음의 각 줄은 오른쪽 끝에 붙인다.
	int ItemRow[ItemCount]{};
	float ItemX[ItemCount]{};
	auto GroupWidth = [&](const EItem* Group, int Count)
	{
		float Total = 0.0f;
		for (int i = 0; i < Count; ++i)
			Total += (i > 0 ? Gap : 0.0f) + ButtonWidths[Group[i]];
		return Total;
	};
	auto PlaceGroup = [&](const EItem* Group, int Count, int StartRow, bool bAlignRight)
	{
		int Row = StartRow, RowFirst = 0;
		float RowUsed = 0.0f;
		auto FinishRow = [&](int End)
		{
			float X = bAlignRight ? std::max(0.0f, Avail - RowUsed) : 0.0f;
			for (int i = RowFirst; i < End; ++i)
			{
				ItemRow[Group[i]] = Row;
				ItemX[Group[i]] = X;
				X += ButtonWidths[Group[i]] + Gap;
			}
		};
		for (int i = 0; i < Count; ++i)
		{
			const float ItemWidth = ButtonWidths[Group[i]];
			if (RowUsed > 0.0f && RowUsed + Gap + ItemWidth > Avail)
			{
				FinishRow(i);
				++Row;
				RowFirst = i;
				RowUsed = 0.0f;
			}
			RowUsed += (RowUsed > 0.0f ? Gap : 0.0f) + ItemWidth;
		}
		FinishRow(Count);
		return Row + 1; // 다음 묶음이 시작할 줄
	};
	const int LeftCount = IM_ARRAYSIZE(LeftItems), RightCount = IM_ARRAYSIZE(RightItems);
	int Rows = 0;
	if (GroupWidth(LeftItems, LeftCount) + Gap * 4.0f + GroupWidth(RightItems, RightCount) <= Avail)
	{
		PlaceGroup(LeftItems, LeftCount, 0, false);
		Rows = PlaceGroup(RightItems, RightCount, 0, true);
	}
	else
	{
		Rows = PlaceGroup(RightItems, RightCount, PlaceGroup(LeftItems, LeftCount, 0, false), true);
	}

	const float Height = std::min(Rect.Height,
	                              Rows * ImGui::GetFrameHeight() + (Rows - 1) * Gap + Padding * 2.0f);
	// UE처럼 뷰포트 상단과 양쪽 가장자리에 빈틈없이 붙인다.
	const ImVec2 Position{ContentOrigin.x + Rect.X, ContentOrigin.y + Rect.Y};
	ToolbarRects[ViewIndex] = {Position.x, Position.y, Width, Height};
	ToolbarHeights[ViewIndex] = Height;
	ImGui::SetCursorScreenPos(Position);
	ImGui::PushID(ViewIndex);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {Padding, Padding});
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {Gap, Gap});
	ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
	ImGui::PushStyleColor(ImGuiCol_ChildBg, EditorColor::BgOverlay);
	if (ImGui::BeginChild("ViewportToolbar", {Width, Height}, ImGuiChildFlags_AlwaysUseWindowPadding,
	                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
			ActiveViewIndex = ViewIndex;
		for (int ItemIndex = 0; ItemIndex < ItemCount; ++ItemIndex)
		{
			const EItem Item = static_cast<EItem>(ItemIndex);
			const FItemDesc& Desc = Items[Item];
			const float ButtonWidth = ButtonWidths[Item];
			ImGui::SetCursorPos({Padding + ItemX[Item], Padding + ItemRow[Item] * (ImGui::GetFrameHeight() + Gap)});

			const bool bGizmoItem = Item >= Select && Item <= Space;
			// PIE 게임 화면에서는 에디터 카메라·기즈모·스폰을 쓸 수 없다.
			const bool bDisabled = (bGizmoItem && !Gizmo) || (Item == Space && bScaleMode) ||
			                       (bGameView && (bGizmoItem || Item == Projection || Item == ViewMode || Item == Speed));
			// 지금 선택된 기즈모 모드는 눌린 색으로 표시한다.
			const bool bSelected = Gizmo && ((Item == Select && Gizmo->GetMode() == EGizmoMode::Select) ||
			                                 (Item >= Move && Item <= Scale && static_cast<int>(Gizmo->GetMode()) == Item - Move));

			EditorStyle::PushSelectedButton(bSelected);
			ImGui::BeginDisabled(bDisabled);
			ImGui::PushID(Item);
			bool bClicked = false;
			if (Desc.Glyph != EGlyph::None)
			{
				bClicked = ImGui::Button("##Glyph", {ButtonWidth, ImGui::GetFrameHeight()});
				ImDrawList* DrawList = ImGui::GetWindowDrawList();
				const ImVec2 Min = ImGui::GetItemRectMin(), Max = ImGui::GetItemRectMax();
				const ImVec2 Center{(Min.x + Max.x) * 0.5f, (Min.y + Max.y) * 0.5f};
				const ImU32 Color = EditorColor::TextSecondary;
				const float Line = std::max(1.0f, EditorStyle::Scale(1.2f));
				if (Desc.Glyph == EGlyph::Kebab)
				{
					// ⋮ 세로 점 세 개
					const float Step = EditorStyle::Scale(5.0f), Radius = EditorStyle::Scale(1.6f);
					for (int Dot = -1; Dot <= 1; ++Dot)
						DrawList->AddCircleFilled({Center.x, Center.y + Step * Dot}, Radius, Color);
				}
				else if (Desc.Glyph == EGlyph::SelectCursor)
				{
					// UE 선택 모드 커서 화살표
					const float S = EditorStyle::Scale(6.0f);
					const ImVec2 Tip{Center.x - S * 0.55f, Center.y - S * 0.90f};
					const ImVec2 LeftBottom{Center.x - S * 0.55f, Center.y + S * 0.70f};
					const ImVec2 RightWing{Center.x + S * 0.65f, Center.y + S * 0.15f};
					DrawList->AddTriangleFilled(Tip, LeftBottom, RightWing, Color);
					DrawList->AddQuadFilled(
					    {Center.x - S * 0.15f, Center.y + S * 0.42f},
					    {Center.x + S * 0.18f, Center.y + S * 0.28f},
					    {Center.x + S * 0.46f, Center.y + S * 0.90f},
					    {Center.x + S * 0.16f, Center.y + S * 1.02f},
					    Color);
				}
				else
				{
					// 田(쿼드) 또는 □(싱글) 외곽선
					const float Half = EditorStyle::Scale(7.0f);
					const ImVec2 BoxMin{Center.x - Half, Center.y - Half}, BoxMax{Center.x + Half, Center.y + Half};
					DrawList->AddRect(BoxMin, BoxMax, Color, EditorStyle::Scale(1.5f), 0, Line);
					if (Desc.Glyph == EGlyph::Quad)
					{
						DrawList->AddLine({Center.x, BoxMin.y}, {Center.x, BoxMax.y}, Color, Line);
						DrawList->AddLine({BoxMin.x, Center.y}, {BoxMax.x, Center.y}, Color, Line);
					}
				}
			}
			else if (Desc.Icon)
				bClicked = ViewportToolbarWidgets::IconButton("##Item", Desc.Icon, Desc.Label, Desc.bChevron, ButtonWidth);
			else
				bClicked = ImGui::Button(Desc.Label, {ButtonWidth, 0.0f});
			ImGui::PopID();
			if (bClicked)
			{
				ActiveViewIndex = ViewIndex;
				if (Item == LayoutToggle)
				{
					// UE처럼 바로 전환한다. 싱글 → 마지막 다중 패널(기본 쿼드), 다중 패널 → 이 뷰만 싱글
					RequestedLayoutMode = CurrentLayoutMode == ELayoutMode::Single ? LastMultiPaneLayout : ELayoutMode::Single;
					RequestedSingleViewIndex = ViewIndex;
					bHasLayoutRequest = true;
				}
				else if (PopupIds[Item])
					ImGui::OpenPopup(PopupIds[Item]);
				else if (Item == Select)
					Gizmo->SetMode(EGizmoMode::Select);
				else if (Item >= Move && Item <= Scale)
					Gizmo->SetMode(static_cast<EGizmoMode>(Item - Move));
				else if (Item == Space)
					Gizmo->SetSpace(Gizmo->GetSpace() == EGizmoSpace::World ? EGizmoSpace::Local : EGizmoSpace::World);
			}
			if (PopupIds[Item])
				PopupAnchors[Item] = EditorStyle::LastItemAnchor();
			ImGui::EndDisabled();
			EditorStyle::PopSelectedButton(bSelected);
			if (Desc.Tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !ImGui::IsPopupOpen(PopupIds[Item] ? PopupIds[Item] : ""))
				ImGui::SetTooltip("%s", Desc.Tooltip);
		}

		if (EditorStyle::BeginButtonPopup("Projection", PopupAnchors[Projection], EditorStyle::Scale(360.0f)))
		{
			DrawProjectionMenu(*Client);
			ImGui::EndPopup();
		}
		if (EditorStyle::BeginButtonPopup("CameraSpeed", PopupAnchors[Speed], EditorStyle::Scale(300.0f)))
		{
			DrawCameraSpeedMenu();
			ImGui::EndPopup();
		}
		if (EditorStyle::BeginButtonPopup("ViewMode", PopupAnchors[ViewMode], EditorStyle::Scale(220.0f)))
		{
			DrawViewModeMenu(*Client);
			ImGui::EndPopup();
		}
		if (EditorStyle::BeginButtonPopup("Show", PopupAnchors[Show], EditorStyle::Scale(240.0f)))
		{
			DrawShowMenu();
			ImGui::EndPopup();
		}
		if (EditorStyle::BeginButtonPopup("Render", PopupAnchors[Render]))
		{
			DrawRenderMenu();
			ImGui::EndPopup();
		}
		if (EditorStyle::BeginButtonPopup("Layout", PopupAnchors[Layout], EditorStyle::Scale(250.0f)))
		{
			DrawLayoutMenu(ViewIndex);
			ImGui::EndPopup();
		}
	}
	ImGui::EndChild();
	ImGui::PopStyleColor();
	ImGui::PopStyleVar(3);
	ImGui::PopID();
}

// UE 뷰포트의 투영 메뉴: 원근 / 직교 6방향 / 시야 설정
void FViewportsPanel::DrawProjectionMenu(FEditorViewportClient& Client)
{
	using namespace ViewportToolbarWidgets;
	const ELevelViewportType Current = Client.GetViewportType();

	SectionHeader("Perspective");
	if (IconMenuItem(ProjectionIcons[0], ProjectionLabels[0], Current == ELevelViewportType::Perspective, EIndicator::Radio))
		Client.SetViewportType(ELevelViewportType::Perspective);

	SectionHeader("Orthographic");
	for (const ELevelViewportType Type : OrthoOrder)
	{
		const int Index = static_cast<int>(Type);
		if (IconMenuItem(ProjectionIcons[Index], ProjectionLabels[Index], Current == Type, EIndicator::Radio))
			Client.SetViewportType(Type);
	}

	SectionHeader("View");
	// Location/Rotation의 세 칸이 좁아 보이지 않도록 넉넉히 준다.
	ImGui::PushItemWidth(EditorStyle::Scale(220.0f));
	if (Client.IsPerspective())
	{
		float Fov = Client.GetViewFOV();
		if (ImGui::DragFloat("Field of View", &Fov, 0.1f, 1.0f, 179.0f, "%.1f") && std::isfinite(Fov))
			Client.SetViewFOV(FMath::Clamp(Fov, 1.0f, 179.0f));
	}
	else
	{
		float OrthoWidth = Client.GetOrthoWidth();
		if (ImGui::DragFloat("Ortho Width (cm)", &OrthoWidth, 10.0f, 0.01f, 1000000.0f) && std::isfinite(OrthoWidth))
			Client.SetOrthoWidth(FMath::Clamp(OrthoWidth, 0.01f, 1000000.0f));
	}
	float Near = Client.GetNearClip(), Far = Client.GetFarClip();
	bool bChanged = ImGui::InputFloat("Near Clip Plane", &Near);
	bChanged |= ImGui::InputFloat("Far Clip Plane", &Far);
	if (bChanged && std::isfinite(Near) && std::isfinite(Far) && Near > 0.0f && Far > Near)
		Client.SetClipPlanes(Near, Far);

	SectionHeader("Transform");
	FVector Location = Client.GetViewLocation();
	if (ImGui::DragFloat3("Location (cm)", &Location.X, 1.0f) &&
	    std::isfinite(Location.X) && std::isfinite(Location.Y) && std::isfinite(Location.Z))
		Client.SetViewLocation(Location);
	FRotator Rotation = Client.GetViewRotation();
	float Angles[] = {Rotation.Pitch, Rotation.Yaw, Rotation.Roll};
	if (ImGui::DragFloat3("Rotation", Angles, 0.1f) &&
	    std::isfinite(Angles[0]) && std::isfinite(Angles[1]) && std::isfinite(Angles[2]))
		Client.SetViewRotation(FRotator(Angles[0], Angles[1], Angles[2]));
	ImGui::PopItemWidth();
}

// UE의 카메라 속도 팝업
void FViewportsPanel::DrawCameraSpeedMenu()
{
	if (!EditorSettings)
		return;
	using namespace ViewportToolbarWidgets;
	auto& Settings = EditorSettings->GetMutableSettings();
	SectionHeader("Camera Speed");
	ImGui::SetNextItemWidth(-FLT_MIN);
	// 0.1~100은 범위가 넓어 로그 스케일로 해야 낮은 속도도 조절할 수 있다
	SliderFloatWithTextEntry("##Speed", &Settings.CameraSpeed, 0.1f, 100.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + EditorStyle::Scale(280.0f));
	ImGui::TextDisabled("Hold the right mouse button and scroll to change the speed quickly.");
	ImGui::PopTextWrapPos();
	SectionHeader("Settings");
	ImGui::SetNextItemWidth(EditorStyle::Scale(160.0f));
	SliderFloatWithTextEntry("Mouse Sensitivity", &Settings.MouseSensitivity, 0.01f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
}

// UE의 뷰 모드 메뉴: 라이팅 포함 / 라이팅 제외 / 와이어프레임 / 버퍼 시각화 / 디버그
void FViewportsPanel::DrawViewModeMenu(FEditorViewportClient& Client)
{
	using namespace ViewportToolbarWidgets;
	const EViewportMode Current = Client.GetViewportMode();
	auto Item = [&](EViewportMode Mode)
	{
		const int Index = static_cast<int>(Mode);
		if (IconMenuItem(ViewModeIcons[Index], ViewModeLabels[Index], Current == Mode, EIndicator::Radio))
			Client.SetViewportMode(Mode);
	};
	Item(EViewportMode::Solid);
	Item(EViewportMode::Unlit);
	Item(EViewportMode::Wireframe);
	SectionHeader("Buffer Visualization");
	Item(EViewportMode::SceneDepth);
	Item(EViewportMode::WorldNormal);
	SectionHeader("Debug");
	Item(EViewportMode::LightCulling);
	Item(EViewportMode::Cascade);

	if (EditorSettings && Current == EViewportMode::SceneDepth)
	{
		SectionHeader("Scene Depth");
		ImGui::SetNextItemWidth(EditorStyle::Scale(120.0f));
		if (ImGui::DragFloat("Max Distance", &EditorSettings->GetMutableSettings().SceneDepthMaxRange,
		                     50.0f, 10.0f, 1000000.0f, "%.1f cm", ImGuiSliderFlags_AlwaysClamp))
			EditorSettings->ApplySceneDepthRange();
	}
}

// UE의 뷰포트 레이아웃 팝업. 큰 패널은 항상 View 0(원근)이 맡는다.
void FViewportsPanel::DrawLayoutMenu(int32 ViewIndex)
{
	using namespace ViewportToolbarWidgets;
	auto Request = [&](ELayoutMode Mode)
	{
		if (Mode != ELayoutMode::Single)
			LastMultiPaneLayout = Mode;
		RequestedLayoutMode = Mode;
		RequestedSingleViewIndex = ViewIndex;
		bHasLayoutRequest = true;
		ImGui::CloseCurrentPopup();
	};
	auto Row = [&](const char* Title, std::initializer_list<ELayoutMode> Modes)
	{
		SectionHeader(Title);
		bool bFirst = true;
		for (const ELayoutMode Mode : Modes)
		{
			if (!bFirst)
				ImGui::SameLine();
			bFirst = false;
			const int Index = static_cast<int>(Mode);
			if (LayoutButton(LayoutIcons[Index], Mode == CurrentLayoutMode, LayoutTooltips[Index]))
				Request(Mode);
		}
	};
	Row("One Pane", {ELayoutMode::Single});
	Row("Two Panes", {ELayoutMode::TwoPanes, ELayoutMode::TwoPanesStacked});
	Row("Three Panes", {ELayoutMode::ThreePanesLeft, ELayoutMode::ThreePanesRight,
	                    ELayoutMode::ThreePanesTop, ELayoutMode::ThreePanesBottom});
	Row("Four Panes", {ELayoutMode::QuadSplit, ELayoutMode::FourPanesLeft, ELayoutMode::FourPanesRight,
	                   ELayoutMode::FourPanesTop, ELayoutMode::FourPanesBottom});

	ImGui::Separator();
	// UE의 "뷰포트 최대화": 이 뷰만 크게 보거나 이전 다중 패널 레이아웃으로 돌아간다.
	const bool bMaximized = CurrentLayoutMode == ELayoutMode::Single;
	if (IconMenuItem(nullptr, "Maximize Viewport", bMaximized, EIndicator::Check))
		Request(bMaximized ? LastMultiPaneLayout : ELayoutMode::Single);
}

void FViewportsPanel::DrawSpawnMenu(FEditorViewportClient& Client)
{
	ImGui::BeginDisabled(!World || (IsPlayingQuery && IsPlayingQuery()));
	auto Spawn = [&](const char* Label, UClass* Class)
	{
		if (ImGui::MenuItem(Label))
		{
			AActor* Actor = World->SpawnActor(Class);
			if (Actor)
			{
				if (USceneComponent* Root = Actor->GetRootComponent())
					Root->SetRelativeLocation(Client.GetViewLocation() + Client.GetViewForward() * 500.0f);
				if (OnActorSpawned)
					OnActorSpawned(Actor);
			}
		}
	};
	ImGui::SeparatorText("Basic");
	Spawn("Camera", ACameraActor::StaticClass());
	Spawn("Portal", APortalActor::StaticClass());
	Spawn("Player Start", APlayerStart::StaticClass());
	Spawn("Level Transition Trigger", ALevelTransitionTrigger::StaticClass());
	Spawn("Character", ACharacter::StaticClass());
	// 게임 모듈의 캐릭터는 이름으로 알지 않고 ACharacter 파생 클래스를 찾아 나열한다 (UE Place Actors와 같은 방식).
	{
		TArray<UClass*> CharacterClasses;
		GetDerivedClasses(ACharacter::StaticClass(), CharacterClasses, true);
		std::sort(CharacterClasses.begin(), CharacterClasses.end(),
		          [](const UClass* A, const UClass* B) { return A->Name < B->Name; });
		for (UClass* Class : CharacterClasses)
		{
			if (!Class || !Class->Constructor)
				continue; // 추상 클래스는 만들 수 없다
			const FString Label = Class->Name.size() > 1 && Class->Name[0] == 'A' ? Class->Name.substr(1) : Class->Name;
			Spawn(Label.c_str(), Class);
		}
	}
	Spawn("Text", ATextRenderActor::StaticClass());
	ImGui::SeparatorText("Meshes");
	Spawn("Skeletal Mesh", ASkeletalMeshActor::StaticClass());
	Spawn("Static Mesh", AStaticMeshActor::StaticClass());
	ImGui::SeparatorText("Lights");
	Spawn("Ambient Light", AAmbientLightActor::StaticClass());
	Spawn("Directional Light", ADirectionalLightActor::StaticClass());
	Spawn("Point Light", APointLightActor::StaticClass());
	Spawn("Spot Light", ASpotLightActor::StaticClass());
	ImGui::SeparatorText("Effects");
	Spawn("Decal", ADecalActor::StaticClass());
	Spawn("Height Fog", AExponentialHeightFogActor::StaticClass());
	Spawn("Sky Sphere", ASkySphereActor::StaticClass());
	Spawn("Particle System", AParticleSystemActor::StaticClass());
	ImGui::SeparatorText("Car");
	// 차 종류(ASimpleVehicle, 게임 모듈의 ARover 등)는 AWheeledVehicle 파생 클래스를 찾아 나열한다.
	// AWheeledVehicle 자체는 모양이 없는 공통 부모라 목록에 넣지 않는다.
	{
		TArray<UClass*> VehicleClasses;
		GetDerivedClasses(AWheeledVehicle::StaticClass(), VehicleClasses, true);
		std::sort(VehicleClasses.begin(), VehicleClasses.end(),
		          [](const UClass* A, const UClass* B) { return A->Name < B->Name; });
		for (UClass* Class : VehicleClasses)
		{
			if (!Class || !Class->Constructor)
				continue;
			const FString Label = Class->Name.size() > 1 && Class->Name[0] == 'A' ? Class->Name.substr(1) : Class->Name;
			Spawn(Label.c_str(), Class);
		}
	}

	ImGui::SeparatorText("Photo Puzzle");
	if (UClass* PhotoCamClass = FindClass("APhotoCaptureCameraActor"))
		Spawn("Photo Capture Camera", PhotoCamClass);
	if (UClass* PhotoPickupClass = FindClass("APhotoPickupActor"))
		Spawn("Photo Pickup", PhotoPickupClass);
	if (UClass* CatClass = FindClass("ACatActor"))
		Spawn("Cat", CatClass);
	if (UClass* PhotoCuttableClass = FindClass("UPhotoCuttableComponent"))
	{
		if (ImGui::MenuItem("Photo Cuttable Mesh"))
		{
			AActor* Actor = World->SpawnActor(AStaticMeshActor::StaticClass());
			if (Actor)
			{
				if (USceneComponent* Root = Actor->GetRootComponent())
					Root->SetRelativeLocation(Client.GetViewLocation() + Client.GetViewForward() * 500.0f);
				Actor->AddComponent(PhotoCuttableClass, NAME_None, true);
				if (OnActorSpawned)
					OnActorSpawned(Actor);
			}
		}
	}

	ImGui::EndDisabled();
	if (World)
		ImGui::TextDisabled("%d actors", World->GetActorNum());
}

// 언리얼의 그리드 크기 버튼처럼 자주 쓰는 간격을 고르거나 직접 입력한다.
void FViewportsPanel::DrawSpawnMenuForActiveView()
{
	if (FEditorViewportClient* Client = GetViewportClient(ActiveViewIndex))
		DrawSpawnMenu(*Client);
}

int32 FViewportsPanel::GetGridSpacing() const
{
	return EditorSettings ? EditorSettings->GetSettings().GridSpacing : 1;
}

bool FViewportsPanel::IsLocationSnapEnabled() const
{
	return EditorSettings && EditorSettings->GetSettings().bLocationSnap && EditorSettings->GetSettings().LocationSnapSize > 0.0f;
}

void FViewportsPanel::SetLocationSnapEnabled(bool bEnabled)
{
	if (EditorSettings)
	{
		FEditorSettings& Settings = EditorSettings->GetMutableSettings();
		Settings.bLocationSnap = bEnabled;
		Settings.LocationSnapSize = bEnabled ? (Settings.LocationSnapSize > 0.0f ? Settings.LocationSnapSize : 10.0f) : 0.0f;
	}
}

float FViewportsPanel::GetLocationSnapSize() const
{
	return EditorSettings ? EditorSettings->GetSettings().LocationSnapSize : 1.0f;
}

namespace
{
	struct FSnapMenuStyle
	{
		const char* Title;
		const char* PresetFormat;
		const char* InputFormat;
		float DragSpeed;
		float MinStep;
		float MaxStep;
		float SelectionTolerance;
		bool bClearStepWhenOff = false;
	};

	void DrawSnapSettings(const FSnapMenuStyle& Style, std::initializer_list<float> Presets,
		bool& bEnabled, float& Step)
	{
		ImGui::SeparatorText(Style.Title);
		if (ImGui::MenuItem("Off", nullptr, !(bEnabled && Step > 0.0f)))
		{
			bEnabled = false;
			if (Style.bClearStepWhenOff)
				Step = 0.0f;
		}

		for (const float Preset : Presets)
		{
			char Label[24];
			std::snprintf(Label, sizeof(Label), Style.PresetFormat, Preset);
			if (ImGui::MenuItem(Label, nullptr, bEnabled && std::fabs(Step - Preset) < Style.SelectionTolerance))
			{
				Step = Preset;
				bEnabled = true;
			}
		}

		ImGui::SeparatorText("Custom Step");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::DragFloat("##SnapStep", &Step, Style.DragSpeed, Style.MinStep, Style.MaxStep, Style.InputFormat))
		{
			Step = FMath::Clamp(Step, Style.MinStep, Style.MaxStep);
			bEnabled = Step > 0.0f;
		}
	}
}

void FViewportsPanel::DrawSnapMenu()
{
	if (!EditorSettings)
		return;
	FEditorSettings& Settings = EditorSettings->GetMutableSettings();
	DrawSnapSettings({"Location Snap", "%g cm", "%.2g cm", 1.0f, 0.0f, 100000.0f, 1e-4f, true},
		{1.0f, 5.0f, 10.0f, 50.0f, 100.0f, 500.0f, 1000.0f}, Settings.bLocationSnap, Settings.LocationSnapSize);
}

bool FViewportsPanel::IsRotationSnapEnabled() const
{
	return EditorSettings && EditorSettings->GetSettings().bRotationSnap;
}

float FViewportsPanel::GetRotationSnapDegrees() const
{
	return EditorSettings ? EditorSettings->GetSettings().RotationSnapDegrees : 5.0f;
}

bool FViewportsPanel::IsScaleSnapEnabled() const
{
	return EditorSettings && EditorSettings->GetSettings().bScaleSnap;
}

float FViewportsPanel::GetScaleSnapSize() const
{
	return EditorSettings ? EditorSettings->GetSettings().ScaleSnapSize : 0.25f;
}

void FViewportsPanel::DrawRotationSnapMenu()
{
	if (!EditorSettings)
		return;
	FEditorSettings& Settings = EditorSettings->GetMutableSettings();
	DrawSnapSettings({"Rotation Snap", "%g°", "%.1f°", 0.5f, 0.1f, 180.0f, 1e-3f},
		{5.0f, 10.0f, 15.0f, 30.0f, 45.0f, 60.0f, 90.0f, 120.0f},
		Settings.bRotationSnap, Settings.RotationSnapDegrees);
}

void FViewportsPanel::DrawScaleSnapMenu()
{
	if (!EditorSettings)
		return;
	FEditorSettings& Settings = EditorSettings->GetMutableSettings();
	DrawSnapSettings({"Scale Snap", "%g", "%.4g", 0.01f, 0.001f, 100.0f, 1e-5f},
		{0.0625f, 0.125f, 0.25f, 0.5f, 1.0f, 10.0f}, Settings.bScaleSnap, Settings.ScaleSnapSize);
}

void FViewportsPanel::DrawGridMenu()
{
	if (!EditorSettings)
		return;
	int32& Spacing = EditorSettings->GetMutableSettings().GridSpacing;
	ImGui::SeparatorText("Grid");
	for (const int32 Preset : {1, 5, 10, 50, 100, 500, 1000})
	{
		char Label[16];
		std::snprintf(Label, sizeof(Label), "%d", Preset);
		if (ImGui::MenuItem(Label, nullptr, Spacing == Preset))
			Spacing = Preset;
	}
	// Snap size와 같은 입력 방식(끌어서 조절, 더블클릭으로 직접 입력)이고 정수만 받는다.
	ImGui::SetNextItemWidth(EditorStyle::Scale(120.0f));
	if (ImGui::DragInt("Grid size (10 cm)", &Spacing, 1.0f, 1, 100000, "%d"))
		Spacing = FMath::Clamp(Spacing, 1, 100000);
}

