#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"

// 디테일 패널의 2열(이름 | 값) 표와 공용 입력 위젯 (UE의 SDetailsView 행/열 배치에 해당).
namespace DetailsPrivate
{
	float GDetailsNameColumnRatio = 0.42f;

	int32 GPropertyGridDepth = 0;

	int32 GStructIndentLevel = 0;

	TArray<FPropertyGridTableState> GPropertyGridTableStack;

	void DrawPropertyGridLabel(const char* LabelText)
	{
		if (GStructIndentLevel > 0)
		{
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + static_cast<float>(GStructIndentLevel) * EditorStyle::Scale(12.0f));
		}
		const float AvailWidth = ImGui::GetContentRegionAvail().x;
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(LabelText);
		if (ImGui::IsItemHovered() && ImGui::CalcTextSize(LabelText).x > AvailWidth)
		{
			ImGui::SetTooltip("%s", LabelText);
		}
	}

	// 구조체(멤버의 멤버) 행의 라벨: 접기 화살표가 붙은 트리 노드. 펼쳐져 있으면 true
	// 들여쓰기는 GStructIndentLevel이 맡으므로 TreePush는 하지 않는다.
	bool DrawPropertyGridTreeLabel(const char* LabelText)
	{
		if (GStructIndentLevel > 0)
		{
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + static_cast<float>(GStructIndentLevel) * EditorStyle::Scale(12.0f));
		}
		ImGui::AlignTextToFramePadding();
		const ImGuiTreeNodeFlags Flags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
		return ImGui::TreeNodeEx(LabelText, Flags);
	}

	bool BeginPropertyGridTable(const char* TableId)
	{
		const float PaddingX = EditorStyle::Scale(6.0f);
		const float PaddingY = EditorStyle::Scale(4.0f);
		const float AvailWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
		const float MinLabelInner = EditorStyle::Scale(60.0f);
		const float MaxLabelInner = (std::max)(MinLabelInner, AvailWidth - EditorStyle::Scale(90.0f) - PaddingX * 2.0f);
		const float TargetLabelInner = std::clamp(AvailWidth * GDetailsNameColumnRatio - PaddingX * 2.0f, MinLabelInner, MaxLabelInner);

		ImGui::PushStyleColor(ImGuiCol_TableBorderLight, EditorColor::ToVec4(EditorColor::Border));
		ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, EditorColor::ToVec4(EditorColor::BorderStrong));
		ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(PaddingX, PaddingY));

		// ImGuiTableFlags_BordersInner로 행 사이 가로선과 중앙 세로 구분선만 그리고 바깥쪽 테두리는 없앤다.
		// 열 폭 조절은 EndPropertyGridTable의 가로 전용 스플리터로 모든 카테고리에서 동기화한다.
		const ImGuiTableFlags Flags =
		    ImGuiTableFlags_BordersInner |
		    ImGuiTableFlags_NoSavedSettings |
		    ImGuiTableFlags_SizingFixedFit;

		if (!ImGui::BeginTable(TableId, 2, Flags))
		{
			ImGui::PopStyleVar();
			ImGui::PopStyleColor(2);
			return false;
		}

		ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, TargetLabelInner);
		ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoResize);

		FPropertyGridTableState State;
		State.Table = ImGui::GetCurrentTable();
		State.DividerId = ImGui::GetID("##GridColSplitter");
		State.bOpen = true;
		GPropertyGridTableStack.Add(State);
		++GPropertyGridDepth;
		return true;
	}

	void EndPropertyGridTable()
	{
		if (GPropertyGridTableStack.IsEmpty())
		{
			return;
		}

		const FPropertyGridTableState State = GPropertyGridTableStack.Last();
		GPropertyGridTableStack.Pop();
		if (GPropertyGridDepth > 0)
		{
			--GPropertyGridDepth;
		}

		ImGui::EndTable();

		if (State.bOpen && State.Table && State.Table->Columns.size() >= 2)
		{
			const ImRect TableRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			const float DividerX = State.Table->Columns[0].MaxX;
			const float HalfHit = EditorStyle::Scale(4.0f);
			const ImRect HitRect(DividerX - HalfHit, TableRect.Min.y, DividerX + HalfHit, TableRect.Max.y);

			ImGui::ItemAdd(HitRect, State.DividerId, nullptr, ImGuiItemFlags_NoNav);
			bool bHovered = false;
			bool bHeld = false;
			ImGui::ButtonBehavior(HitRect, State.DividerId, &bHovered, &bHeld, ImGuiButtonFlags_FlattenChildren | ImGuiButtonFlags_NoNavFocus);

			if (bHovered || bHeld)
			{
				// 옆(가로) 조절 커서만 허용한다.
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
				const ImU32 HighlightCol = bHeld ? EditorColor::AccentBright : EditorColor::BorderStrong;
				ImGui::GetWindowDrawList()->AddLine(
				    ImVec2(DividerX, TableRect.Min.y),
				    ImVec2(DividerX, TableRect.Max.y),
				    HighlightCol,
				    EditorStyle::Scale(2.0f));
			}

			if (bHeld)
			{
				const float TotalW = (std::max)(1.0f, TableRect.GetWidth());
				const float MinColW = EditorStyle::Scale(60.0f);
				const float MaxColW = (std::max)(MinColW, TotalW - EditorStyle::Scale(90.0f));
				const float NewColW = std::clamp(ImGui::GetIO().MousePos.x - TableRect.Min.x, MinColW, MaxColW);
				GDetailsNameColumnRatio = std::clamp(NewColW / TotalW, 0.15f, 0.80f);
			}
		}

		ImGui::PopStyleVar();
		ImGui::PopStyleColor(2);
	}

	FDragSettings GetDragSettings(const FPropertyMeta& Meta, float DefaultSpeed)
	{
		const float Min = (std::max)(Meta.UIMin, Meta.ClampMin);
		const float Max = (std::min)(Meta.UIMax, Meta.ClampMax);
		const bool bHasRange = Min > -FLT_MAX || Max < FLT_MAX;
		return {Meta.Delta > 0.0f ? Meta.Delta : DefaultSpeed, bHasRange ? Min : 0.0f, bHasRange ? Max : 0.0f};
	}

	FString TruncateTextToWidth(const FString& Text, float MaxWidth)
	{
		if (MaxWidth <= 0.0f || Text.empty())
		{
			return {};
		}
		if (ImGui::CalcTextSize(Text.c_str()).x <= MaxWidth)
		{
			return Text;
		}

		const char* Ellipsis = "...";
		if (ImGui::CalcTextSize(Ellipsis).x > MaxWidth)
		{
			return {};
		}

		// UTF-8 문자 경계를 따라 줄여 멀티바이트 이름이 깨지지 않게 한다.
		size_t BestLen = 0;
		for (size_t i = 1; i <= Text.size(); ++i)
		{
			if (i < Text.size() && (static_cast<unsigned char>(Text[i]) & 0xC0) == 0x80)
			{
				continue;
			}
			const FString Candidate = Text.substr(0, i) + Ellipsis;
			if (ImGui::CalcTextSize(Candidate.c_str()).x <= MaxWidth)
			{
				BestLen = i;
			}
			else
			{
				break;
			}
		}
		return BestLen > 0 ? Text.substr(0, BestLen) + Ellipsis : FString(Ellipsis);
	}

	void DrawComponentClassSuffix(
	    const FString& DisplayedLabel,
	    const FString& FullLabel,
	    const char* ClassRawName,
	    const ImVec2& RowStart,
	    float RowWidth,
	    bool bRowHovered)
	{
		if (!ClassRawName || !ClassRawName[0])
		{
			return;
		}

		const FString FullClass = std::format("({})", ClassRawName);
		const float PadRight = ImGui::GetStyle().FramePadding.x;
		const float MinGap = EditorStyle::Scale(8.0f);
		const float RightEdge = RowStart.x + RowWidth - PadRight;
		const float LabelEndX = RowStart.x + ImGui::GetTreeNodeToLabelSpacing() + ImGui::CalcTextSize(DisplayedLabel.c_str()).x;
		const float FullClassWidth = ImGui::CalcTextSize(FullClass.c_str()).x;

		// 기본은 우측 정렬이되 왼쪽 컴포넌트 이름과 겹치지 않게 시작 X를 민다.
		const float TextX = (std::max)(RightEdge - FullClassWidth, LabelEndX + MinGap);
		const float AvailableClassWidth = RightEdge - TextX;
		FString DrawnClass = TruncateTextToWidth(FullClass, AvailableClassWidth);
		if (DrawnClass == "...")
		{
			DrawnClass.clear();
		}
		if (!DrawnClass.empty())
		{
			ImGui::GetWindowDrawList()->AddText(
			    ImVec2(TextX, RowStart.y), EditorColor::TextSecondary, DrawnClass.c_str());
		}

		if (bRowHovered && !ImGui::GetDragDropPayload() && (DisplayedLabel != FullLabel || DrawnClass != FullClass))
		{
			ImGui::SetTooltip("%s %s", FullLabel.c_str(), FullClass.c_str());
		}
	}

	int32 ToIntBound(float Value)
	{
		if (Value <= static_cast<float>(INT_MIN))
			return INT_MIN;
		if (Value >= static_cast<float>(INT_MAX))
			return INT_MAX;
		return static_cast<int32>(Value);
	}

	// 드래그 범위와 별개로, Ctrl+클릭으로 직접 입력한 값도 Clamp 범위로 자른다.
	void ClampToMeta(float* Values, int32 Count, const FPropertyMeta& Meta)
	{
		if (!Meta.HasClamp())
		{
			return;
		}
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Values[Index] = std::clamp(Values[Index], Meta.ClampMin, Meta.ClampMax);
		}
	}

	bool DrawAxisControl(const FString& Label, float& Value, float Speed, float MinValue, float MaxValue, float ResetValue, ImU32 Color)
	{
		return DrawMultiAxisControl(Label, Value, false, Speed, MinValue, MaxValue, ResetValue, Color);
	}

	bool DrawVector3Controller(const FString& Label, float* Values, float ResetValue, float ColumnWidth)
	{
		const bool Mixed[3] = {};
		bool AxisChanged[3] = {};
		return DrawMultiVector3Controller(Label, Values, Mixed, AxisChanged, ResetValue, ColumnWidth);
	}

	bool DrawRotatorAsXYZ(const FString& _label, FRotator& _rotator)
	{
		float Euler[3] = {_rotator.Roll, _rotator.Pitch, _rotator.Yaw};
		const bool isChanged = DrawVector3Controller(_label, Euler, 0.0f, 55.0f);
		if (isChanged)
		{
			_rotator.Roll = Euler[0];
			_rotator.Pitch = Euler[1];
			_rotator.Yaw = Euler[2];
		}
		return isChanged;
	}

	FString GetAssetDisplayName(const FString& Path)
	{
		fs::path AssetPath(Path);
		if (AssetPath.stem() == "Atlas")
		{
			return AssetPath.parent_path().filename().string();
		}
		return AssetPath.stem().string();
	}

	FString ToLowerCopy(FString Text)
	{
		std::transform(Text.begin(), Text.end(), Text.begin(), [](unsigned char C) { return static_cast<char>(std::tolower(C)); });
		return Text;
	}

	uint32 ToUIntBound(float Value)
	{
		if (Value <= 0.0f)
			return 0;
		if (Value >= static_cast<float>(UINT_MAX))
			return UINT_MAX;
		return static_cast<uint32>(Value);
	}

	bool DrawMultiAxisControl(
	    const FString& Label,
	    float& Value,
	    bool bMixed,
	    float Speed,
	    float MinValue,
	    float MaxValue,
	    float ResetValue,
	    ImU32 Color)
	{
		bool bChanged = false;
		const float LineHeight = ImGui::GetFrameHeight();
		const ImVec2 ButtonSize = {LineHeight + EditorStyle::Scale(2.0f), LineHeight};

		EditorStyle::PushTintedButton(Color);
		if (ImGui::Button(Label.c_str(), ButtonSize))
		{
			Value = ResetValue;
			bChanged = true;
		}
		ImGui::PopStyleColor(3);

		ImGui::SameLine();
		const FString DragId = "##" + Label;
		bChanged |= ImGui::DragFloat(DragId.c_str(), &Value, Speed, MinValue, MaxValue, bMixed ? "---" : "%.2f");
		return bChanged;
	}

	bool DrawMultiVector3Controller(
	    const FString& Label,
	    float Values[3],
	    const bool Mixed[3],
	    bool OutAxisChanged[3],
	    float ResetValue,
	    float ColumnWidth,
	    const FPropertyMeta* Meta)
	{
		(void)ColumnWidth;
		const FDragSettings Drag = GetDragSettings(Meta ? *Meta : FPropertyMeta{}, 0.1f);
		OutAxisChanged[0] = OutAxisChanged[1] = OutAxisChanged[2] = false;
		ImGuiIO& IO = ImGui::GetIO();
		auto BoldFont = IO.FontDefault ? IO.FontDefault : IO.Fonts->Fonts[0];
		const bool bUseOwnTable = (GPropertyGridDepth == 0);

		bool bAnyChanged = false;
		ImGui::PushID(Label.c_str());
		if (!bUseOwnTable || BeginPropertyGridTable(Label.c_str()))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DrawPropertyGridLabel(Label.c_str());

			ImGui::TableSetColumnIndex(1);
			const float Gap = EditorStyle::Scale(2.0f);
			const float ButtonWidth = ImGui::GetFrameHeight() + EditorStyle::Scale(2.0f);
			const float Available = ImGui::GetContentRegionAvail().x;
			const bool bStackAxes = Available < EditorStyle::Scale(165.0f);
			const float ValueWidth = bStackAxes
			                             ? ImMax(1.0f, Available - ButtonWidth - Gap)
			                             : ImMax(3.0f, Available - 3.0f * ButtonWidth - 5.0f * Gap);
			ImGui::PushMultiItemsWidths(bStackAxes ? 1 : 3, ValueWidth);
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{Gap, ImGui::GetStyle().ItemSpacing.y});
			ImGui::PushFont(BoldFont);

			OutAxisChanged[0] = DrawMultiAxisControl("X", Values[0], Mixed[0], Drag.Speed, Drag.Min, Drag.Max, ResetValue, EditorColor::AxisX);
			ImGui::PopItemWidth();

			if (bStackAxes)
				ImGui::PushItemWidth(ValueWidth);
			else
				ImGui::SameLine();
			OutAxisChanged[1] = DrawMultiAxisControl("Y", Values[1], Mixed[1], Drag.Speed, Drag.Min, Drag.Max, ResetValue, EditorColor::AxisY);
			ImGui::PopItemWidth();

			if (bStackAxes)
				ImGui::PushItemWidth(ValueWidth);
			else
				ImGui::SameLine();
			OutAxisChanged[2] = DrawMultiAxisControl("Z", Values[2], Mixed[2], Drag.Speed, Drag.Min, Drag.Max, ResetValue, EditorColor::AxisZ);
			ImGui::PopItemWidth();

			bAnyChanged = OutAxisChanged[0] || OutAxisChanged[1] || OutAxisChanged[2];

			ImGui::PopFont();
			ImGui::PopStyleVar();
			if (bUseOwnTable)
			{
				EndPropertyGridTable();
			}
		}
		ImGui::PopID();
		return bAnyChanged;
	}
}
