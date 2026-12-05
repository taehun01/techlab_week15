#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"
#include "Editor/Details/DetailCustomization.h"

namespace DetailsPrivate
{
	void DrawActorHeader(AActor* Actor, UActorComponent*& OutSelectedComponent, FEditorUndoHistory* UndoHistory)
	{
		if (!Actor)
		{
			return;
		}

		static char ComponentNameInputBuf[256] = {};

		// UE 디테일 패널 머리: 왼쪽에 액터 이름, 오른쪽 끝에 강조색 + 가 붙은 "Add" 버튼
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(Actor->GetName().c_str());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("UUID: %u", Actor->GetUUID());

		const char* AddLabel = "Add";
		const float PlusSize = EditorStyle::Scale(10.0f);
		const float PlusGap = EditorStyle::Scale(6.0f);
		const ImVec2 FramePadding = ImGui::GetStyle().FramePadding;
		const float AddWidth = FramePadding.x * 2.0f + PlusSize + PlusGap + ImGui::CalcTextSize(AddLabel).x + EditorStyle::Scale(4.0f);
		ImGui::SameLine();
		ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - AddWidth));
		ImGui::PushStyleColor(ImGuiCol_Button, EditorColor::BgElevated);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, EditorColor::BgAccentHover);
		const bool bAddClicked = ImGui::Button("##AddComponent", {AddWidth, ImGui::GetFrameHeight()});
		ImGui::PopStyleColor(2);
		{
			const ImVec2 Min = ImGui::GetItemRectMin(), Max = ImGui::GetItemRectMax();
			const float CenterY = (Min.y + Max.y) * 0.5f;
			const float PlusX = Min.x + FramePadding.x + PlusSize * 0.5f;
			const float Thick = std::max(2.0f, EditorStyle::Scale(2.0f));
			const ImU32 PlusColor = EditorColor::AccentBright;
			ImDrawList* DrawList = ImGui::GetWindowDrawList();
			DrawList->AddRectFilled({PlusX - PlusSize * 0.5f, CenterY - Thick * 0.5f}, {PlusX + PlusSize * 0.5f, CenterY + Thick * 0.5f}, PlusColor);
			DrawList->AddRectFilled({PlusX - Thick * 0.5f, CenterY - PlusSize * 0.5f}, {PlusX + Thick * 0.5f, CenterY + PlusSize * 0.5f}, PlusColor);
			DrawList->AddText({PlusX + PlusSize * 0.5f + PlusGap, CenterY - ImGui::GetTextLineHeight() * 0.5f},
			                  ImGui::GetColorU32(ImGuiCol_Text), AddLabel);
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Add a component to this actor");
		if (bAddClicked)
		{
			ImGui::OpenPopup("AddComponentPopup");
		}

		const auto AddComponentAnchor = EditorStyle::LastItemAnchor();

		if (EditorStyle::BeginButtonPopup("AddComponentPopup", AddComponentAnchor, EditorStyle::Scale(320.0f)))
		{
			ImGui::Text("Component Name:");
			ImGui::SameLine();
			ImGui::InputText("##Component Name", ComponentNameInputBuf, sizeof(ComponentNameInputBuf));
			TArray<UClass*> Classes;
			GetDerivedClasses(UActorComponent::StaticClass(), Classes);
			std::sort(Classes.begin(), Classes.end(), [](const UClass* A, const UClass* B)
			          { return A->Name < B->Name; });
			const auto Category = [](const UClass* Class) -> const char*
			{
				const FString& Name = Class->Name;
				if (Name.find("Light") != FString::npos || Name.find("Fog") != FString::npos)
					return "Lighting";
				if (Name.find("Camera") != FString::npos || Name.find("SpringArm") != FString::npos)
					return "Camera";
				if (Name.find("Audio") != FString::npos)
					return "Audio";
				if (Name.find("Movement") != FString::npos)
					return "Movement";
				if (Name.find("Collision") != FString::npos || Name.find("Shape") != FString::npos ||
				    Name.find("Box") != FString::npos || Name.find("Sphere") != FString::npos || Name.find("Capsule") != FString::npos)
					return "Collision";
				if (Name.find("Mesh") != FString::npos || Name.find("Render") != FString::npos ||
				    Name.find("Particle") != FString::npos || Name.find("Decal") != FString::npos || Name.find("Billboard") != FString::npos)
					return "Rendering";
				if (Name.find("Script") != FString::npos)
					return "Scripting";
				return "Common";
			};
			const char* Categories[] = {"Common", "Rendering", "Lighting", "Camera", "Collision", "Movement", "Audio", "Scripting"};
			for (const char* Group : Categories)
			{
				bool HasClasses = false;
				for (UClass* Class : Classes)
					if (strcmp(Category(Class), Group) == 0)
						HasClasses = true;
				if (!HasClasses || !ImGui::BeginMenu(Group))
					continue;
				for (UClass* Class : Classes)
				{
					if (strcmp(Category(Class), Group) != 0)
						continue;
					if (ImGui::MenuItem(Class->Name.c_str()))
					{
						UActorComponent* Added = Actor->AddComponent(Class, FString(ComponentNameInputBuf));
						OutSelectedComponent = Added;
						if (Added && UndoHistory && UndoHistory->CanRecord())
						{
							TArray<uint8> CompBytes;
							EditorUndoUtils::CaptureObjectBytes(Added, CompBytes);
							FName ParentCompName;
							if (USceneComponent* SceneComp = Cast<USceneComponent>(Added))
							{
								if (USceneComponent* Parent = SceneComp->GetAttachParent(); Parent && Parent->GetOwner() == Actor)
								{
									ParentCompName = Parent->GetFName();
								}
							}
							UndoHistory->Push(EditorUndoUtils::MakeComponentAddRemoveCommand(
							    "Add Component",
							    Actor->GetFName(),
							    Added->GetFName(),
							    Class->Name,
							    ParentCompName,
							    {},
							    std::move(CompBytes),
							    true));
						}
						ComponentNameInputBuf[0] = '\0';
						ImGui::CloseCurrentPopup();
					}
				}
				ImGui::EndMenu();
			}
			ImGui::EndPopup();
		}
	}
}

using namespace DetailsPrivate;

bool FDetailsPanel::Init()
{
	// 클래스·구조체별 전용 UI는 등록부가 맡는다 (UE PropertyEditor 모듈의 커스터마이즈 등록).
	FDetailCustomizationRegistry::RegisterDefaultCustomizations();
	ImGuiIO& io = ImGui::GetIO();

	// 기본 폰트도 배율에 맞춰 다시 래스터화할 수 있도록 벡터 폰트를 명시한다.
	io.Fonts->AddFontDefaultVector();

	// 폰트 파일은 엔진 폴더 루트에 있다. 작업 디렉터리는 프로젝트 폴더이므로 절대 경로로 연다.
	const FString fontPath = FPaths::EngineFileUtf8("EngineResources/Fonts/NanumSquareR.ttf");
	float fontSize = 15.0f;
	const ImWchar* koreanRanges = io.Fonts->GetGlyphRangesKorean();

	CustomFont = io.Fonts->AddFontFromFileTTF(fontPath.c_str(), fontSize, nullptr, koreanRanges);
	if (CustomFont)
		io.FontDefault = CustomFont;
	assert(CustomFont != nullptr);

	return true;
}

void FDetailsPanel::Tick(float DeltaTime)
{
}

const ULightComponent* FDetailsPanel::GetSelectedLight() const
{
	UActorComponent* Component = TargetComponent;
	while (Component && Component->IsHiddenInDetails())
	{
		USceneComponent* SceneComponent = Cast<USceneComponent>(Component);
		Component = SceneComponent ? SceneComponent->GetAttachParent() : nullptr;
	}
	return Cast<ULightComponent>(Component);
}

void FDetailsPanel::DrawShadowPreview()
{
	const ULightComponent* Light = GetSelectedLight();
	if (!Light || !QueryShadowPreview || !ImGuiRenderer)
		return;
	if (!ImGui::CollapsingHeader("Shadow Maps", ImGuiTreeNodeFlags_DefaultOpen))
		return;
	FTexture2DArray* Atlas = nullptr;
	TArray<FLightShadowRenderData> Shadows;
	if (!QueryShadowPreview(Light, Atlas, Shadows) || !Atlas || !Atlas->GetWidth() || !Atlas->GetHeight())
	{
		ImGui::TextDisabled("No shadow map available for this light in the active view.");
		return;
	}
	ImGui::SliderFloat("Preview Contrast", &ShadowPreviewContrast, 1.0f, 256.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
	const float Width = float(Atlas->GetWidth());
	const float Height = float(Atlas->GetHeight());
	const float DisplayWidth = ImGui::GetContentRegionAvail().x;
	if (DisplayWidth <= 0)
		return;
	static const char* PointFaces[] = {"+X", "-X", "+Z", "-Z", "+Y", "-Y"};
	for (int32 i = 0; i < Shadows.Num(); ++i)
	{
		const auto& Shadow = Shadows[i];
		const FRect& Rect = Shadow.AtlasRect;
		if (Rect.Width <= 0 || Rect.Height <= 0)
			continue;
		ImGui::PushID(i);
		if (Light->GetLightType() == ELightType::Point)
			ImGui::Text("Face %s", PointFaces[i % 6]);
		else if (Light->GetLightType() == ELightType::Directional)
			ImGui::Text("Cascade %d", i + 1);
		ImGui::TextDisabled("Slice %u | %.0f x %.0f", Shadow.AtlasIndex, Rect.Width, Rect.Height);

		const ImVec2 UV0(Rect.X / Width, Rect.Y / Height);
		const ImVec2 UV1((Rect.X + Rect.Width) / Width, (Rect.Y + Rect.Height) / Height);

		if (!ImGuiRenderer->DrawShadowMap(Atlas->GetSRV(), Shadow.AtlasIndex,
		                                  ImVec2(DisplayWidth, DisplayWidth * Rect.Height / Rect.Width), UV0, UV1, ShadowPreviewContrast))
			ImGui::TextDisabled("Shadow preview shader is unavailable.");
		ImGui::PopID();
	}
}

void FDetailsPanel::CommitPendingObjectEdit()
{
	PropertyEdits.Commit();
}

void FDetailsPanel::OnRender()
{
	ImGui::SetNextWindowSize(ImVec2(400, 200), ImGuiCond_FirstUseEver);

	ImGui::Begin("Details", GetOpenFlag());
	bFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	PropertyEdits.Configure(World, UndoHistory);
	PropertyEdits.EndFrame();
	FScopedPropertyEditSession EditSession(PropertyEdits);

	if (TargetActors.Num() > 1)
	{
		TArray<UObject*> ActorObjs;
		TArray<UObject*> RootCompObjs;
		for (AActor* Actor : TargetActors)
		{
			if (!Actor)
				continue;
			ActorObjs.Add(Actor);
			USceneComponent* Root = Actor->GetRootComponent();
			while (Root && Root->IsHiddenInDetails())
			{
				Root = Root->GetAttachParent();
			}
			if (Root)
			{
				RootCompObjs.Add(Root);
			}
		}

		const TArray<UClass*> CommonActorClasses = GetCommonClassChain(ActorObjs);
		const char* CommonActorTypeName = !CommonActorClasses.IsEmpty() ? CommonActorClasses.Last()->Name.c_str() : "AActor";
		ImGui::Text("%d Actors Selected (%s)", TargetActors.Num(), CommonActorTypeName);
		if (ImGui::IsItemHovered())
		{
			ImGui::BeginTooltip();
			const int32 ShowLimit = (std::min)(TargetActors.Num(), 12);
			for (int32 i = 0; i < ShowLimit; ++i)
			{
				if (TargetActors[i])
					ImGui::TextUnformatted(TargetActors[i]->GetName().c_str());
			}
			if (TargetActors.Num() > ShowLimit)
			{
				ImGui::TextDisabled("... +%d more", TargetActors.Num() - ShowLimit);
			}
			ImGui::EndTooltip();
		}
		ImGui::Separator();

		ImGui::PushID("MultiActorProperties");
		DrawMultiProperties(ActorObjs, CustomFont);
		FDetailCustomizationRegistry::CustomizeMultiDetails(ActorObjs, CustomFont);
		ImGui::PopID();

		if (RootCompObjs.Num() == ActorObjs.Num() && !RootCompObjs.IsEmpty())
		{
			ImGui::PushID("MultiComponentProperties");
			ImGui::SeparatorText("Shared Component Properties");
			DrawMultiProperties(RootCompObjs, CustomFont);
			FDetailCustomizationRegistry::CustomizeMultiDetails(RootCompObjs, CustomFont);
			ImGui::PopID();
		}
	}
	else if (TargetActor)
	{
		// 빌보드처럼 디테일에 숨겨진 컴포넌트가 선택되면 노출되는 부모로 올린다.
		// (예: 라이트는 빌보드를 클릭해서 고르지만 수치는 SpotLight 쪽에 있다)
		while (TargetComponent && TargetComponent->IsHiddenInDetails())
		{
			USceneComponent* HiddenComponent = Cast<USceneComponent>(TargetComponent);
			TargetComponent = HiddenComponent ? HiddenComponent->GetAttachParent() : nullptr;
		}

		UActorComponent* SelectCandidateComponent = TargetComponent;

		DrawActorHeader(TargetActor, TargetComponent, UndoHistory);
		DrawCompoenetList(TargetActor, TargetComponent);
		if (SelectCandidateComponent != TargetComponent)
			PropertyEdits.Commit();
		ImGui::Separator();

		// 액터 -> 컴포넌트 순으로, 클래스별 프로퍼티 표시
		ImGui::PushID(TargetActor);
		DrawProperties(TargetActor, CustomFont);
		FDetailCustomizationRegistry::CustomizeDetails(TargetActor, CustomFont);
		ImGui::PopID();

		if (TargetComponent)
		{
			ImGui::PushID(TargetComponent);
			ImGui::SeparatorText("Component Properties");
			DrawProperties(TargetComponent, CustomFont);
			// 컴포넌트 클래스별 추가 섹션 (스크립트, 스켈레탈 메시, 머티리얼 슬롯 등)
			FDetailCustomizationRegistry::CustomizeDetails(TargetComponent, CustomFont);
			DrawShadowPreview();

			if (SelectCandidateComponent != TargetComponent)
			{
				SelectComponent(TargetComponent);
			}
			ImGui::PopID();
		}

		if (PendingDeleteComponent)
		{
			if (DeleteCallback)
			{
				DeleteCallback(PendingDeleteComponent);
			}

			PendingDeleteComponent = nullptr;
		}
	}
	PropertyEdits.EndFrame();
	ImGui::End();
}

void FDetailsPanel::SelectComponent(UActorComponent* Component)
{
	if (TargetComponent != Component)
		PropertyEdits.Commit();
	if (!Component)
	{
		TargetComponent = nullptr;
		EditingNameComponent = nullptr;
		bFocusNameEdit = false;

		if (Callback)
			Callback(nullptr);

		return;
	}

	TargetComponent = Component;

	if (Callback)
		Callback(TargetComponent);
}

void FDetailsPanel::DrawCompoenetList(AActor* SelectedActor, UActorComponent*& OutSelectedComponent)
{
	if (!SelectedActor)
	{
		return;
	}

	if (PendingDragComponent && PendingDroppedComponent)
	{
		TryReparent(PendingDroppedComponent, PendingDragComponent);
		PendingDragComponent = nullptr;
		PendingDroppedComponent = nullptr;
	}

	if (PendingRootComponent)
	{
		USceneComponent* NewRoot = PendingRootComponent;
		PendingRootComponent = nullptr;
		USceneComponent* OldRoot = SelectedActor->GetRootComponent();
		USceneComponent* ExtParent = (OldRoot && OldRoot->GetAttachParent() && OldRoot->GetAttachParent()->GetOwner() != SelectedActor)
		                                 ? OldRoot->GetAttachParent()
		                                 : nullptr;
		const FName OldRootName = OldRoot ? OldRoot->GetFName() : FName();
		const FName NewRootName = NewRoot ? NewRoot->GetFName() : FName();
		const FName ExtParentActor = (ExtParent && ExtParent->GetOwner()) ? ExtParent->GetOwner()->GetFName() : FName();
		const FName ExtParentComp = ExtParent ? ExtParent->GetFName() : FName();
		if (SelectedActor->MakeRootComponent(NewRoot))
		{
			if (UndoHistory && UndoHistory->CanRecord())
			{
				UndoHistory->Push(EditorUndoUtils::MakeRootComponentCommand(
				    SelectedActor->GetFName(), OldRootName, NewRootName, ExtParentActor, ExtParentComp));
			}
			OutSelectedComponent = NewRoot;
			if (Callback)
				Callback(NewRoot);
		}
	}
	USceneComponent* Root = SelectedActor->GetRootComponent();

	// UE처럼 컴포넌트 트리를 액터 이름 아래 별도 테두리 상자에 둔다. 아래 가장자리를 끌어 높이를 바꿀 수 있다.
	int32 RowCount = 1;
	for (UActorComponent* Component : SelectedActor->GetComponents())
		if (Component && !Component->IsHiddenInDetails())
			++RowCount;
	const float RowHeight = ImGui::GetFrameHeight();
	const float BoxHeight = std::clamp(static_cast<float>(RowCount), 3.0f, 10.0f) * RowHeight + ImGui::GetStyle().WindowPadding.y * 2.0f;
	ImGui::PushStyleColor(ImGuiCol_ChildBg, EditorColor::BgDeepest);
	const bool bBoxVisible = ImGui::BeginChild("##ComponentTree", {0.0f, BoxHeight},
	                                           ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY);
	ImGui::PopStyleColor();
	if (!bBoxVisible)
	{
		ImGui::EndChild();
		return;
	}

	// 첫 줄: "액터 이름 (Instance)". 누르면 루트 컴포넌트를 고른다. 여기에 끌어 놓으면 루트에 붙는다.
	{
		const FString InstanceLabel = SelectedActor->GetName() + " (Instance)";
		// 선택 표시는 아래 루트 컴포넌트 줄이 맡으므로 이 줄은 강조하지 않는다.
		if (ImGui::Selectable(InstanceLabel.c_str(), false) && Root)
			OutSelectedComponent = Root;
		if (ImGui::BeginDragDropTarget())
		{
			USceneComponent* Child = nullptr;
			if (const auto* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::Component))
				Child = *static_cast<USceneComponent* const*>(Payload->Data);
			if (const auto* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::Actor))
				Child = (*static_cast<AActor* const*>(Payload->Data))->GetRootComponent();
			if (EditorHierarchy::CanAttach(Child, Root))
			{
				PendingDroppedComponent = Child;
				PendingDragComponent = Root;
			}
			ImGui::EndDragDropTarget();
		}
	}
	ImGui::Indent(EditorStyle::Scale(12.0f));
	struct FTreeScope
	{
		~FTreeScope()
		{
			ImGui::Unindent(EditorStyle::Scale(12.0f));
			ImGui::EndChild();
		}
	} TreeScope;
	if (Root)
		DrawSceneComponentNode(Root, Root, OutSelectedComponent);
	bool bNeedsSeparator = Root && !Root->IsHiddenInDetails();

	// Draw ActorComponent
	for (UActorComponent* ActorComp : SelectedActor->GetComponents())
	{
		if (!ActorComp || ActorComp->IsHiddenInDetails() || Cast<USceneComponent>(ActorComp))
		{
			continue;
		}

		if (bNeedsSeparator)
		{
			ImGui::Separator();
			bNeedsSeparator = false;
		}
		ImGui::PushID(ActorComp);
		ImGuiTreeNodeFlags Flags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
		if (ActorComp == OutSelectedComponent)
		{
			Flags |= ImGuiTreeNodeFlags_Selected;
		}

		FString Label = ActorComp->GetName();
		const ImVec2 RowStart = ImGui::GetCursorScreenPos();
		const float RowWidth = ImGui::GetContentRegionAvail().x;
		const float MaxLabelWidth = RowWidth - ImGui::GetTreeNodeToLabelSpacing() - ImGui::GetStyle().FramePadding.x;
		const FString DisplayedLabel = TruncateTextToWidth(Label, MaxLabelWidth);
		const bool bEditingThis = (EditingNameComponent == ActorComp);

		ImGui::TreeNodeEx("ActorComponentNode", Flags, "%s", bEditingThis ? "" : DisplayedLabel.c_str());
		const bool bRowHovered = ImGui::IsItemHovered();

		if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
		{
			OutSelectedComponent = ActorComp;
		}

		bool Rename = bRowHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
		if (ImGui::BeginPopupContextItem("Component Context"))
		{
			if (ImGui::MenuItem("Rename", "F2"))
				Rename = true;
			if (ImGui::MenuItem("Delete", nullptr, false, ActorComp != Root))
				PendingDeleteComponent = ActorComp;
			ImGui::EndPopup();
		}

		DrawComponentNameEditor(ActorComp, OutSelectedComponent, Rename);
		if (EditingNameComponent != ActorComp)
		{
			const char* ClassRawName = ActorComp->GetClass() ? ActorComp->GetClass()->Name.c_str() : "";
			DrawComponentClassSuffix(DisplayedLabel, Label, ClassRawName, RowStart, RowWidth, bRowHovered);
		}

		ImGui::PopID();
	}
}

void FDetailsPanel::DrawSceneComponentNode(USceneComponent* Component, USceneComponent* Root, UActorComponent*& OutSelectedComponent)
{
	// 빌보드 같은 에디터 표시용 컴포넌트는 트리에 노출하지 않는다
	if (!Component || Component->IsHiddenInDetails())
		return;

	// 숨겨진 자식만 있는 노드가 펼침 화살표를 갖지 않도록 노출되는 자식만 센다
	TArray<USceneComponent*> Children;
	for (USceneComponent* Child : Component->GetAttachChildren())
	{
		if (Child && Child->GetOwner() == Component->GetOwner() && !Child->IsHiddenInDetails())
		{
			Children.Add(Child);
		}
	}

	const bool bIsLeaf = Children.IsEmpty();
	bIsEditingName = (EditingNameComponent == Component);

	ImGuiTreeNodeFlags Flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen;
	if (Component == OutSelectedComponent)
	{
		Flags |= ImGuiTreeNodeFlags_Selected;
	}
	if (bIsLeaf)
	{
		Flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	}

	FString Label = Component->GetName();
	if (Component == Root)
		Label += " (Root)";

	ImGui::PushID(Component);
	const ImVec2 RowStart = ImGui::GetCursorScreenPos();
	const float RowWidth = ImGui::GetContentRegionAvail().x;
	const float MaxLabelWidth = RowWidth - ImGui::GetTreeNodeToLabelSpacing() - ImGui::GetStyle().FramePadding.x;
	const FString DisplayedLabel = TruncateTextToWidth(Label, MaxLabelWidth);
	const bool bOpen = ImGui::TreeNodeEx("ComponentNode", Flags, "%s", bIsEditingName ? "" : DisplayedLabel.c_str());
	const bool bRowHovered = ImGui::IsItemHovered();

	USceneComponent* DragComponent = Component;

	// source: Root 제외, 현재 Component를 payload에 담음
	if (EditingNameComponent != Component && ImGui::BeginDragDropSource())
	{
		ImGui::SetDragDropPayload(EditorDragDrop::Component, &Component, sizeof(USceneComponent*));
		ImGui::TextUnformatted(Component->GetName().c_str());
		ImGui::EndDragDropSource();
	}
	// target: 모든 행이 가능, payload를 받아 현재 Component를 부모로 사용
	if (ImGui::BeginDragDropTarget())
	{
		if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::Component))
		{
			USceneComponent* DroppedComponent = *static_cast<USceneComponent**>(Payload->Data);
			if (EditorHierarchy::CanAttach(DroppedComponent, DragComponent))
			{
				PendingDroppedComponent = DroppedComponent;
				PendingDragComponent = DragComponent;
			}
		}
		if (const auto* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::Actor))
		{
			auto* Dropped = (*static_cast<AActor* const*>(Payload->Data))->GetRootComponent();
			if (EditorHierarchy::CanAttach(Dropped, Component))
			{
				PendingDroppedComponent = Dropped;
				PendingDragComponent = Component;
			}
		}
		ImGui::EndDragDropTarget();
	}

	if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
		OutSelectedComponent = Component;
	bool Rename = (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left));
	if (ImGui::BeginPopupContextItem("Component Context"))
	{
		if (ImGui::MenuItem("Rename", "F2"))
			Rename = true;
		if (ImGui::MenuItem("Make Root Component", nullptr, false, Component != Root && Component->CanEditTransform()))
			PendingRootComponent = Component;
		if (ImGui::MenuItem("Delete", nullptr, false, Component != Root))
			PendingDeleteComponent = Component;
		ImGui::EndPopup();
	}
	DrawComponentNameEditor(Component, OutSelectedComponent, Rename);
	if (EditingNameComponent != Component)
	{
		const char* ClassRawName = Component->GetClass() ? Component->GetClass()->Name.c_str() : "";
		DrawComponentClassSuffix(DisplayedLabel, Label, ClassRawName, RowStart, RowWidth, bRowHovered);
	}

	if (bOpen && !bIsLeaf)
	{
		for (USceneComponent* Child : Children)
		{
			DrawSceneComponentNode(Child, Root, OutSelectedComponent);
		}
		ImGui::TreePop();
	}

	ImGui::PopID();
}

void FDetailsPanel::DrawComponentNameEditor(UActorComponent* Component, UActorComponent*& Selected, bool bRequested)
{
	const bool bF2 = Component == Selected && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
	                 !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F2, false);
	if (bRequested || bF2)
	{
		Selected = Component;
		EditingNameComponent = Component;
		strncpy_s(ComponentNameEditBuffer, Component->GetName().c_str(), _TRUNCATE);
		bFocusNameEdit = true;
	}
	if (EditingNameComponent != Component)
		return;
	if (bFocusNameEdit)
	{
		ImGui::SetKeyboardFocusHere();
		bFocusNameEdit = false;
	}
	const bool bEnter = ImGui::InputText("##ComponentRename", ComponentNameEditBuffer, sizeof(ComponentNameEditBuffer), ImGuiInputTextFlags_EnterReturnsTrue);
	const bool bCancel = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
	if (bEnter || bCancel || ImGui::IsItemDeactivated())
	{
		if (!bCancel && ComponentNameEditBuffer[0])
		{
			FName Name(ComponentNameEditBuffer);
			UActorComponent* Existing = Component->GetOwner()->FindComponentByName(Name);
			if (!Existing || Existing == Component)
			{
				const FName OldName = Component->GetFName();
				if (OldName != Name)
				{
					Component->SetName(Name);
					if (UndoHistory && UndoHistory->CanRecord() && Component->GetOwner())
					{
						UndoHistory->Push(EditorUndoUtils::MakeComponentRenameCommand(
						    Component->GetOwner()->GetFName(), OldName, Name));
					}
				}
			}
			else
				KRS_LOG(Warning, "A component with this name already exists in this actor.");
		}
		EditingNameComponent = nullptr;
	}
}

void FDetailsPanel::TryReparent(USceneComponent* DroppedComponent, USceneComponent* DragComponent)
{
	if (!DroppedComponent)
	{
		return;
	}
	AActor* ChildActor = DroppedComponent->GetOwner();
	USceneComponent* OldParent = DroppedComponent->GetAttachParent();
	const FName ChildActorName = ChildActor ? ChildActor->GetFName() : FName();
	const FName ChildCompName = DroppedComponent->GetFName();
	const FName OldParentActorName = (OldParent && OldParent->GetOwner()) ? OldParent->GetOwner()->GetFName() : FName();
	const FName OldParentCompName = OldParent ? OldParent->GetFName() : FName();

	if (EditorHierarchy::Attach(DroppedComponent, DragComponent) &&
	    UndoHistory && UndoHistory->CanRecord() && !ChildActorName.IsNone())
	{
		USceneComponent* NewParent = DroppedComponent->GetAttachParent();
		const FName NewParentActorName = (NewParent && NewParent->GetOwner()) ? NewParent->GetOwner()->GetFName() : FName();
		const FName NewParentCompName = NewParent ? NewParent->GetFName() : FName();
		UndoHistory->Push(EditorUndoUtils::MakeHierarchyAttachCommand(
		    "Reparent Component",
		    ChildActorName, ChildCompName,
		    OldParentActorName, OldParentCompName,
		    NewParentActorName, NewParentCompName));
	}
}

void FDetailsPanel::OnActorDestroyed(AActor* Actor)
{
	PropertyEdits.DiscardActor(Actor);
	if (!Actor)
	{
		return;
	}

	if (EditingNameComponent && EditingNameComponent->GetOwner() == Actor)
	{
		EditingNameComponent = nullptr;
		bIsEditingName = false;
	}
	if (PendingRootComponent && PendingRootComponent->GetOwner() == Actor)
	{
		PendingRootComponent = nullptr;
	}
	if (PendingDeleteComponent && PendingDeleteComponent->GetOwner() == Actor)
	{
		PendingDeleteComponent = nullptr;
	}
	if (PendingDroppedComponent && PendingDroppedComponent->GetOwner() == Actor)
	{
		PendingDroppedComponent = nullptr;
	}
	if (PendingDragComponent && PendingDragComponent->GetOwner() == Actor)
	{
		PendingDragComponent = nullptr;
	}

	const int32 Idx = TargetActors.Find(Actor);
	if (Idx != INDEX_NONE)
	{
		TargetActors.RemoveAt(Idx);
	}

	if (TargetActor == Actor)
	{
		TargetActor = TargetActors.IsEmpty() ? nullptr : TargetActors.Last();
		TargetComponent = TargetActor ? TargetActor->GetRootComponent() : nullptr;
	}
	else if (TargetComponent && TargetComponent->GetOwner() == Actor)
	{
		TargetComponent = TargetActor ? TargetActor->GetRootComponent() : nullptr;
	}
}

FDetailsPanel::~FDetailsPanel()
{
	// delete transform;
}
