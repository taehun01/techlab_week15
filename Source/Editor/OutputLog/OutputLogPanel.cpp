#include "EnginePCH.h"
#include "Editor/OutputLog/OutputLogPanel.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/KurisuEd/Editor.h"
#include "Editor/KurisuEd/EditorEngine.h"

#include "Core/Console/ConsoleManager.h"

#include "Editor/Settings/EditorSettings.h"
#include "Editor/Viewports/ViewportToolbarWidgets.h"
#include "Editor/Viewports/LevelEditorViewport.h"

#include "Components/SkinnedMeshComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Particles/ParticleEmitterInstance.h"
#include "Particles/ParticleTypes.h"
#include "UObject/UObjectIterator.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Engine/GameplayStatics.h"
#include <format>
#include <memory>
#include <utility>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <sstream>
#include "Core/Misc/Paths.h"
#include <fstream>
#include <chrono>

namespace
{
	FString TrimLeftCopy(const char* Text)
	{
		if (!Text)
			return {};
		while (*Text && std::isspace(static_cast<unsigned char>(*Text)))
			++Text;
		return FString(Text);
	}

	bool StartsWithIgnoreCase(const FString& Text, const FString& Prefix)
	{
		if (Prefix.size() > Text.size())
			return false;
		for (size_t i = 0; i < Prefix.size(); ++i)
		{
			if (std::tolower(static_cast<unsigned char>(Text[i])) != std::tolower(static_cast<unsigned char>(Prefix[i])))
				return false;
		}
		return true;
	}

	bool ContainsIgnoreCase(const FString& Text, const FString& Needle)
	{
		if (Needle.empty())
			return true;
		if (Needle.size() > Text.size())
			return false;

		for (size_t i = 0; i <= Text.size() - Needle.size(); ++i)
		{
			bool bMatch = true;
			for (size_t j = 0; j < Needle.size(); ++j)
			{
				if (std::tolower(static_cast<unsigned char>(Text[i + j])) != std::tolower(static_cast<unsigned char>(Needle[j])))
				{
					bMatch = false;
					break;
				}
			}
			if (bMatch)
				return true;
		}
		return false;
	}

	// 명령 파싱 도구는 FConsoleManager와 같은 것을 쓴다.
	using ConsoleUtils::ParseNumber;
	using ConsoleUtils::ParseToggle;
	using ConsoleUtils::EqualsIgnoreCase;

	TArray<FString> TokenizeCommand(const FString& Line)
	{
		return ConsoleUtils::Tokenize(Line);
	}
}

// UE Output Log 색: 일반은 회색, 경고는 노랑, 오류는 빨강. 테마가 바뀌어도 맞도록 그릴 때 정한다.
static ImU32 LogVerbosityColor(ELogVerbosity Verbosity)
{
	switch (Verbosity)
	{
	case ELogVerbosity::Input:
		return EditorColor::TextSecondary;
	case ELogVerbosity::Warning:
		return EditorColor::Warning;
	case ELogVerbosity::Error:
		return EditorColor::Error;
	default:
		return EditorColor::TextMuted;
	}
}

static int TextEditCallbackStub(ImGuiInputTextCallbackData* data)
{
	FOutputLogPanel* OutputLog = (FOutputLogPanel*)data->UserData;
	return OutputLog->TextEditCallback(data);
}

static int Strnicmp(const char* s1, const char* s2, int n)
{
	int d = 0;
	while (n > 0 && (d = toupper(*s2) - toupper(*s1)) == 0 && *s1)
	{
		s1++;
		s2++;
		n--;
	}
	return d;
}

bool FOutputLogPanel::Init()
{
	ClearLog();
	RegisterCommands();

	HistoryPos = -1;
	InputBuf[0] = '\0';

	AutoScroll = true;
	ScrollToBottom = false;

	return true;
}

void FOutputLogPanel::LoadLogFont()
{
	// 이 패널은 시작 로그를 받으려고 ImGui 컨텍스트보다 먼저 만들어진다. 글꼴은 컨텍스트가 생긴 뒤에 읽는다.
	if (LogFont || !ImGui::GetCurrentContext())
		return;

	// UE처럼 로그는 고정폭 글꼴로 보여 준다. 한글 로그가 깨지지 않도록 나눔스퀘어를 합친다.
	ImGuiIO& IO = ImGui::GetIO();
	wchar_t WindowsDir[MAX_PATH]{};
	if (::GetWindowsDirectoryW(WindowsDir, MAX_PATH) > 0)
	{
		const std::filesystem::path MonoPath = std::filesystem::path(WindowsDir) / L"Fonts" / L"consola.ttf";
		std::error_code Error;
		if (std::filesystem::exists(MonoPath, Error))
		{
			LogFont = IO.Fonts->AddFontFromFileTTF(FPaths::ToUtf8(MonoPath).c_str(), 14.0f);
			if (LogFont)
			{
				ImFontConfig Merge;
				Merge.MergeMode = true;
				IO.Fonts->AddFontFromFileTTF(FPaths::EngineFileUtf8("EngineResources/Fonts/NanumSquareR.ttf").c_str(), 14.0f,
				                             &Merge, IO.Fonts->GetGlyphRangesKorean());
			}
		}
	}
}

void FOutputLogPanel::Tick(float DeltaTime)
{
}

void FOutputLogPanel::OnRender()
{
	using namespace ViewportToolbarWidgets;
	ImGui::SetNextWindowSize(ImVec2(520, 600), ImGuiCond_FirstUseEver);

	if (ImGui::Begin("Output Log", GetOpenFlag()))
	{
		RenderContents();
	}
	ImGui::End();
}

void FOutputLogPanel::RenderContents()
{
	using namespace ViewportToolbarWidgets;
	const ImGuiStyle& Style = ImGui::GetStyle();
	bool CopyToClipboard = false;

	//////////////////////////////////////////////////////////
	// 상단 바 (UE): [돋보기 Search Log][Filters v] ............ [Settings v]

	const float FiltersWidth = IconButtonWidth("Filters", true);
	const float SettingsWidth = IconButtonWidth("Settings", true);
	// 검색창은 적당한 길이로 두고, 창이 좁을 때만 남은 폭에 맞춰 줄인다.
	const float SearchRoom = ImGui::GetContentRegionAvail().x - FiltersWidth - SettingsWidth - Style.ItemSpacing.x * 2.0f - EditorStyle::Scale(24.0f);
	const float SearchWidth = std::clamp(SearchRoom, EditorStyle::Scale(120.0f), EditorStyle::Scale(320.0f));

	// 왼쪽에 돋보기를 그릴 자리만큼 안쪽 여백을 준다.
	const ImVec2 SearchPos = ImGui::GetCursorScreenPos();
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {Style.FramePadding.x + IconSize() + EditorStyle::Scale(4.0f), Style.FramePadding.y});
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, EditorStyle::Scale(4.0f));
	ImGui::PushStyleColor(ImGuiCol_FrameBg, EditorColor::BgInput);
	ImGui::SetNextItemWidth(SearchWidth);
	if (ImGui::InputTextWithHint("##SearchLog", "Search Log", Filter.InputBuf, IM_COUNTOF(Filter.InputBuf)))
		Filter.Build();
	ImGui::PopStyleColor();
	ImGui::PopStyleVar(2);
	if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
		ImGui::SetTooltip("Filter syntax:\n"
		                  "error        Include matching lines\n"
		                  "-warning     Exclude matching lines\n"
		                  "error,-warn  Combine filters");
	if (const ImTextureID SearchIcon = GetIcon("Search"); SearchIcon != ImTextureID_Invalid)
	{
		const float CenterY = SearchPos.y + ImGui::GetFrameHeight() * 0.5f;
		const float X = SearchPos.x + Style.FramePadding.x;
		ImGui::GetWindowDrawList()->AddImage(SearchIcon, {X, CenterY - IconSize() * 0.5f}, {X + IconSize(), CenterY + IconSize() * 0.5f},
		                                     {0, 0}, {1, 1}, EditorColor::TextMuted);
	}

	// 드롭다운 버튼은 UE처럼 배경 없이 그린다.
	ImGui::PushStyleColor(ImGuiCol_Button, EditorColor::Transparent);
	ImGui::SameLine();
	if (IconButton("##LogFilters", "Filter", "Filters", true, FiltersWidth))
		ImGui::OpenPopup("LogFiltersPopup");
	const EditorStyle::FPopupAnchor FiltersAnchor = EditorStyle::LastItemAnchor();

	ImGui::SameLine();
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - SettingsWidth));
	if (IconButton("##LogSettings", "Settings", "Settings", true, SettingsWidth))
		ImGui::OpenPopup("LogSettingsPopup");
	const EditorStyle::FPopupAnchor SettingsAnchor = EditorStyle::LastItemAnchor();
	ImGui::PopStyleColor();

	if (EditorStyle::BeginButtonPopup("LogFiltersPopup", FiltersAnchor, EditorStyle::Scale(180.0f)))
	{
		SectionHeader("Verbosity");
		ImGui::Checkbox("Messages", &bShowMessages);
		ImGui::Checkbox("Warnings", &bShowWarnings);
		ImGui::Checkbox("Errors", &bShowErrors);
		ImGui::Checkbox("Commands", &bShowCommands);
		ImGui::Separator();
		if (ImGui::MenuItem("Show All"))
			bShowMessages = bShowWarnings = bShowErrors = bShowCommands = true;
		ImGui::EndPopup();
	}
	if (EditorStyle::BeginButtonPopup("LogSettingsPopup", SettingsAnchor, EditorStyle::Scale(200.0f)))
	{
		ImGui::Checkbox("Auto-scroll", &AutoScroll);
		ImGui::Separator();
		if (ImGui::MenuItem("Copy"))
			CopyToClipboard = true;
		if (ImGui::MenuItem("Clear Log"))
			ClearLog();
		if (ImGui::MenuItem("Save to Logs"))
			SaveFilteredLog();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Save filtered output. Full session logs are also saved automatically to the project's Logs folder.");
		ImGui::EndPopup();
	}

	//////////////////////////////////////////////////////////
	// 로그 본문: 어두운 배경 + 고정폭 글꼴

	const float FooterHeight = Style.ItemSpacing.y + ImGui::GetFrameHeight();
	ImGui::PushStyleColor(ImGuiCol_ChildBg, EditorColor::BgDeepest);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {EditorStyle::Scale(8.0f), EditorStyle::Scale(4.0f)});
	if (ImGui::BeginChild("ScrollingRegion", ImVec2(0, -FooterHeight), ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding,
	                      ImGuiWindowFlags_HorizontalScrollbar))
	{
		if (ImGui::BeginPopupContextWindow())
		{
			if (ImGui::Selectable("Copy"))
				CopyToClipboard = true;
			if (ImGui::Selectable("Clear Log"))
				ClearLog();
			ImGui::EndPopup();
		}

		if (LogFont)
			ImGui::PushFont(LogFont, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Style.ItemSpacing.x, 0.0f));
		if (CopyToClipboard)
			ImGui::LogToClipboard();
		for (const FLogData& item : Items)
		{
			if (!PassVerbosity(item.Verbosity) || !Filter.PassFilter(item.message.c_str()))
				continue;

			ImGui::PushStyleColor(ImGuiCol_Text, LogVerbosityColor(item.Verbosity));
			ImGui::TextUnformatted(item.message.c_str());
			ImGui::PopStyleColor();
		}
		if (CopyToClipboard)
			ImGui::LogFinish();
		if (ScrollToBottom || (AutoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY()))
			ImGui::SetScrollHereY(1.0f);
		ScrollToBottom = false;

		ImGui::PopStyleVar();
		if (LogFont)
			ImGui::PopFont();
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();

	//////////////////////////////////////////////////////////
	// 하단 (UE): [콘솔 Cmd v][Enter Console Command]

	const float CmdWidth = IconButtonWidth("Cmd", true);
	ImGui::PushStyleColor(ImGuiCol_Button, EditorColor::Transparent);
	if (IconButton("##LogCmd", "Console", "Cmd", true, CmdWidth))
		ImGui::OpenPopup("LogCmdPopup");
	const EditorStyle::FPopupAnchor CmdAnchor = EditorStyle::LastItemAnchor();
	ImGui::PopStyleColor();
	if (ImGui::IsItemHovered() && !ImGui::IsPopupOpen("LogCmdPopup"))
		ImGui::SetTooltip("Console command executor");
	if (EditorStyle::BeginButtonPopup("LogCmdPopup", CmdAnchor, EditorStyle::Scale(200.0f)))
	{
		ImGui::MenuItem("Cmd", nullptr, true);
		ImGui::Separator();
		if (ImGui::MenuItem("Show Commands (HELP)"))
			ExecCommand("HELP");
		ImGui::EndPopup();
	}

	ImGui::SameLine();
	RenderCommandInput("##OutputLogInput", InputBuf, IM_COUNTOF(InputBuf), -1.0f, true, true);

	//////////////////////////////////////////////////////////
}

void FOutputLogPanel::RenderCommandInput(const char* InputId, char* Buffer, size_t BufferSize, float Width, bool bUseLogFont, bool bReclaimFocusOnSubmit)
{
	if (!InputId || !Buffer || BufferSize == 0)
		return;

	CurrentInputRenderId = InputId;
	const bool bMatchesActiveInput = (ActiveSuggestionInputId == InputId);

	if (bApplySuggestionCompletion && bMatchesActiveInput)
	{
		std::snprintf(Buffer, BufferSize, "%s", PendingSuggestionText.c_str());
		LastSuggestionQuery = PendingSuggestionText;
		bApplySuggestionCompletion = false;
	}
	if (bReclaimInputFocusNextFrame && bMatchesActiveInput)
	{
		ImGui::SetKeyboardFocusHere();
		bReclaimInputFocusNextFrame = false;
	}

	bool reclaim_focus = false;
	const ImGuiInputTextFlags input_text_flags =
	    ImGuiInputTextFlags_EnterReturnsTrue |
	    ImGuiInputTextFlags_EscapeClearsAll |
	    ImGuiInputTextFlags_CallbackCompletion |
	    ImGuiInputTextFlags_CallbackHistory |
	    ImGuiInputTextFlags_CallbackEdit |
	    ImGuiInputTextFlags_CallbackAlways;
	ImGui::SetNextItemWidth(Width);
	ImGui::PushStyleColor(ImGuiCol_FrameBg, EditorColor::BgInput);
	if (bUseLogFont && LogFont)
		ImGui::PushFont(LogFont, 0.0f);
	if (ImGui::InputTextWithHint(InputId, "Enter Console Command", Buffer, BufferSize, input_text_flags, &TextEditCallbackStub, this))
	{
		if (Buffer[0] != '\0')
		{
			ExecCommand(Buffer);
		}
		Buffer[0] = '\0';
		HistoryPos = -1;
		FilteredSuggestionIndices.Reset();
		SelectedSuggestion = 0;
		bSuppressSuggestions = false;
		LastSuggestionQuery.clear();
		reclaim_focus = bReclaimFocusOnSubmit;
	}
	if (bUseLogFont && LogFont)
		ImGui::PopFont();
	ImGui::PopStyleColor();

	const ImVec2 InputMin = ImGui::GetItemRectMin();
	const ImVec2 InputMax = ImGui::GetItemRectMax();
	const bool bInputActive = ImGui::IsItemActive();

	if (bInputActive)
	{
		ActiveSuggestionInputId = InputId;
	}

	if ((bInputActive || bMatchesActiveInput) && Buffer[0] == '\0')
	{
		FilteredSuggestionIndices.Reset();
		SelectedSuggestion = 0;
		bSuppressSuggestions = false;
		LastSuggestionQuery.clear();
	}

	if (bReclaimFocusOnSubmit)
	{
		ImGui::SetItemDefaultFocus();
	}
	if (reclaim_focus)
		ImGui::SetKeyboardFocusHere(-1); // Auto focus previous widget

	const bool bPopupTarget = (ActiveSuggestionInputId == InputId);
	const bool bShowSuggestions =
	    (bInputActive || (bSuggestionPopupHovered && bPopupTarget)) &&
	    !bSuppressSuggestions &&
	    !FilteredSuggestionIndices.IsEmpty();
	if (bPopupTarget)
	{
		bSuggestionPopupHovered = false;
	}
	if (bShowSuggestions)
	{
		RenderAutocompletePopup(InputMin, InputMax);
	}
	CurrentInputRenderId.clear();
}

bool FOutputLogPanel::PassVerbosity(ELogVerbosity Verbosity) const
{
	switch (Verbosity)
	{
	case ELogVerbosity::Input:
		return bShowCommands;
	case ELogVerbosity::Warning:
		return bShowWarnings;
	case ELogVerbosity::Error:
		return bShowErrors;
	default:
		return bShowMessages;
	}
}

void FOutputLogPanel::SaveFilteredLog()
{
	const auto Directory = FPaths::ProjectDir() / "Logs";
	std::error_code Error;
	std::filesystem::create_directories(Directory, Error);
	const auto Stamp = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	const auto Path = Directory / ("Output-" + std::to_string(Stamp) + ".log");
	std::ofstream File(Path, std::ios::out);
	for (const auto& Item : Items)
		if (PassVerbosity(Item.Verbosity) && Filter.PassFilter(Item.message.c_str()))
			File << Item.message << '\n';
	File.flush();
	const bool bSaved = !Error && File.good();
	File.close();
	if (bSaved)
		KRS_LOG(Info, "Output saved to {}", FPaths::ToUtf8(Path));
	else
		KRS_LOG(Error, "Could not save output to {}", FPaths::ToUtf8(Path));
}

void FOutputLogPanel::ClearLog()
{
	Items.Reset();
}

void FOutputLogPanel::ExecCommand(const FString& CommandLine)
{
	FLog::Log(ELogVerbosity::Input, "# {}\n", CommandLine);
	AddToHistory(CommandLine);
	ScrollToBottom = true;

	// 사용법 안내와 "Unknown command" 로그는 FConsoleManager가 남긴다.
	FConsoleManager::Get().ProcessConsoleInput(CommandLine);
}

int FOutputLogPanel::TextEditCallback(ImGuiInputTextCallbackData* data)
{
	switch (data->EventFlag)
	{
	case ImGuiInputTextFlags_CallbackAlways:
	{
		if (bMoveCursorToEndOnFocus)
		{
			data->CursorPos = data->BufTextLen;
			data->SelectionStart = data->BufTextLen;
			data->SelectionEnd = data->BufTextLen;
			bMoveCursorToEndOnFocus = false;
		}
		if (LastSuggestionQuery != data->Buf || ActiveSuggestionInputId != CurrentInputRenderId)
		{
			ActiveSuggestionInputId = CurrentInputRenderId;
			bSuppressSuggestions = false;
			HistoryPos = -1;
			UpdateSuggestions(data->Buf);
		}
		break;
	}
	case ImGuiInputTextFlags_CallbackEdit:
	{
		ActiveSuggestionInputId = CurrentInputRenderId;
		bSuppressSuggestions = false;
		HistoryPos = -1;
		UpdateSuggestions(data->Buf);
		break;
	}
	case ImGuiInputTextFlags_CallbackCompletion:
	{
		if (!bSuppressSuggestions && !FilteredSuggestionIndices.IsEmpty())
		{
			const int32 ClampedIndex = std::clamp(SelectedSuggestion, 0, FilteredSuggestionIndices.Num() - 1);
			const FConsoleSuggestion& Choice = AllSuggestions[FilteredSuggestionIndices[ClampedIndex]];
			data->DeleteChars(0, data->BufTextLen);
			data->InsertChars(0, Choice.InsertText.c_str());
			LastSuggestionQuery = Choice.InsertText;
			bSuppressSuggestions = true;
			break;
		}

		// 팝업 후보가 없을 때만 기존 단어 단위 prefix 보완으로 폴백
		const char* word_end = data->Buf + data->CursorPos;
		const char* word_start = word_end;
		while (word_start > data->Buf)
		{
			const char c = word_start[-1];
			if (c == ' ' || c == '\t' || c == ',' || c == ';')
				break;
			word_start--;
		}

		ImVector<FString> candidates;
		for (const FConsoleCommandInfo& Command : FConsoleManager::Get().GetCommands())
			if (Strnicmp(Command.Name.c_str(), word_start, (int)(word_end - word_start)) == 0)
				candidates.push_back(Command.Name);

		if (candidates.Size == 1)
		{
			data->DeleteChars((int)(word_start - data->Buf), (int)(word_end - word_start));
			data->InsertChars(data->CursorPos, candidates[0].c_str());
			data->InsertChars(data->CursorPos, " ");
		}
		break;
	}
	case ImGuiInputTextFlags_CallbackHistory:
	{
		if (!bSuppressSuggestions && !FilteredSuggestionIndices.IsEmpty())
		{
			const int32 Count = FilteredSuggestionIndices.Num();
			if (data->EventKey == ImGuiKey_DownArrow)
				SelectedSuggestion = (SelectedSuggestion + 1) % Count;
			else if (data->EventKey == ImGuiKey_UpArrow)
				SelectedSuggestion = (SelectedSuggestion - 1 + Count) % Count;
			bScrollSuggestionToSelection = true;
			break;
		}

		const int prev_history_pos = HistoryPos;
		if (data->EventKey == ImGuiKey_UpArrow)
		{
			if (HistoryPos == -1)
				HistoryPos = History.Num() - 1;
			else if (HistoryPos > 0)
				HistoryPos--;
		}
		else if (data->EventKey == ImGuiKey_DownArrow)
		{
			if (HistoryPos != -1)
				if (++HistoryPos >= History.Num())
					HistoryPos = -1;
		}

		if (prev_history_pos != HistoryPos)
		{
			const char* history_str = (HistoryPos >= 0) ? History[HistoryPos].c_str() : "";
			data->DeleteChars(0, data->BufTextLen);
			data->InsertChars(0, history_str);
			LastSuggestionQuery = history_str;
			bSuppressSuggestions = true;
		}
		break;
	}
	}
	return 0;
}

void FOutputLogPanel::RegisterSuggestion(const char* Badge, const char* DisplayText, const char* InsertText, const char* Hint, bool bIsCVar)
{
	FConsoleSuggestion Item;
	Item.Badge = Badge ? Badge : "";
	Item.DisplayText = DisplayText ? DisplayText : "";
	Item.InsertText = InsertText ? InsertText : "";
	Item.Hint = Hint ? Hint : "";
	Item.bIsCVar = bIsCVar;
	AllSuggestions.Add(std::move(Item));
}

void FOutputLogPanel::UpdateSuggestions(const char* Query)
{
	LastSuggestionQuery = Query ? Query : "";
	const FString Trimmed = TrimLeftCopy(Query);
	FilteredSuggestionIndices.Reset();
	SelectedSuggestion = 0;

	if (Trimmed.empty())
		return;

	TArray<int32> PrefixMatches;
	TArray<int32> SubstringMatches;
	const TArray<FString> QueryTokens = TokenizeCommand(Trimmed);

	for (int32 i = 0; i < AllSuggestions.Num(); ++i)
	{
		const FConsoleSuggestion& Item = AllSuggestions[i];
		if (StartsWithIgnoreCase(Item.InsertText, Trimmed) || StartsWithIgnoreCase(Item.DisplayText, Trimmed))
		{
			PrefixMatches.Add(i);
			continue;
		}

		if (ContainsIgnoreCase(Item.InsertText, Trimmed) || ContainsIgnoreCase(Item.DisplayText, Trimmed))
		{
			SubstringMatches.Add(i);
			continue;
		}

		if (QueryTokens.Num() > 1)
		{
			bool bAllTokensMatch = true;
			for (const FString& Token : QueryTokens)
			{
				if (!ContainsIgnoreCase(Item.InsertText, Token) && !ContainsIgnoreCase(Item.Badge, Token))
				{
					bAllTokensMatch = false;
					break;
				}
			}
			if (bAllTokensMatch)
				SubstringMatches.Add(i);
		}
	}

	for (int32 Index : PrefixMatches)
		FilteredSuggestionIndices.Add(Index);
	for (int32 Index : SubstringMatches)
		FilteredSuggestionIndices.Add(Index);

	bScrollSuggestionToSelection = !FilteredSuggestionIndices.IsEmpty();
}

void FOutputLogPanel::RenderAutocompletePopup(const ImVec2& InputMin, const ImVec2& InputMax)
{
	if (FilteredSuggestionIndices.IsEmpty())
		return;

	SelectedSuggestion = std::clamp(SelectedSuggestion, 0, FilteredSuggestionIndices.Num() - 1);

	const float RowHeight = EditorStyle::Scale(16.5f);
	const float BadgeWidth = EditorStyle::Scale(39.0f);
	const float PopupBorderPad = EditorStyle::Scale(2.0f);
	const int32 MaxVisibleRows = 16;
	const int32 VisibleRows = std::min(FilteredSuggestionIndices.Num(), MaxVisibleRows);
	const float PopupHeight = VisibleRows * RowHeight + PopupBorderPad * 2.0f;
	const float PopupWidth = std::max(EditorStyle::Scale(360.0f), InputMax.x - InputMin.x);

	ImGuiViewport* HostViewport = ImGui::GetWindowViewport();
	ImVec2 PopupPos(InputMin.x, InputMin.y - PopupHeight - EditorStyle::Scale(2.0f));
	if (HostViewport)
	{
		const ImVec2 WorkMin = HostViewport->WorkPos;
		const ImVec2 WorkMax(HostViewport->WorkPos.x + HostViewport->WorkSize.x,
		                     HostViewport->WorkPos.y + HostViewport->WorkSize.y);
		if (PopupPos.y < WorkMin.y)
			PopupPos.y = std::min(InputMax.y + EditorStyle::Scale(2.0f), WorkMax.y - PopupHeight);
		if (PopupPos.x + PopupWidth > WorkMax.x)
			PopupPos.x = std::max(WorkMin.x, WorkMax.x - PopupWidth);
		ImGui::SetNextWindowViewport(HostViewport->ID);
	}

	ImGui::SetNextWindowPos(PopupPos, ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(PopupWidth, PopupHeight), ImGuiCond_Always);

	const ImGuiWindowFlags PopupFlags =
	    ImGuiWindowFlags_Tooltip |
	    ImGuiWindowFlags_NoTitleBar |
	    ImGuiWindowFlags_NoResize |
	    ImGuiWindowFlags_NoMove |
	    ImGuiWindowFlags_NoSavedSettings |
	    ImGuiWindowFlags_NoFocusOnAppearing |
	    ImGuiWindowFlags_NoDocking;

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, PopupBorderPad));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleColor(ImGuiCol_WindowBg, EditorColor::BgElevated);
	ImGui::PushStyleColor(ImGuiCol_Border, EditorColor::BorderStrong);
	ImGui::PushFont(LogFont, ImGui::GetStyle().FontSizeBase * 0.75f);

	if (ImGui::Begin("##OutputLogAutocompletePopup", nullptr, PopupFlags))
	{
		// Output Log가 SetKeyboardFocusHere로 다시 앞으로 오더라도 팝업이 뒤에 가려지지 않게 최상단 유지
		ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
		bSuggestionPopupHovered = ImGui::IsWindowHovered(
		    ImGuiHoveredFlags_AllowWhenBlockedByActiveItem |
		    ImGuiHoveredFlags_ChildWindows);

		ImDrawList* DrawList = ImGui::GetWindowDrawList();
		const float ContentWidth = ImGui::GetContentRegionAvail().x;
		const float FontHeight = ImGui::GetFontSize();

		for (int32 Row = 0; Row < FilteredSuggestionIndices.Num(); ++Row)
		{
			const FConsoleSuggestion& Item = AllSuggestions[FilteredSuggestionIndices[Row]];
			const bool bSelected = (Row == SelectedSuggestion);

			ImGui::PushID(Row);
			const ImVec2 RowMin = ImGui::GetCursorScreenPos();
			const ImVec2 RowMax(RowMin.x + ContentWidth, RowMin.y + RowHeight);

			const bool bClicked = ImGui::InvisibleButton("##SuggestionRow", ImVec2(ContentWidth, RowHeight),
			                                             ImGuiButtonFlags_PressedOnClick | ImGuiButtonFlags_NoHoldingActiveId);
			const bool bHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
			if (bHovered)
			{
				bSuggestionPopupHovered = true;
				const ImVec2 MouseDelta = ImGui::GetIO().MouseDelta;
				if (MouseDelta.x != 0.0f || MouseDelta.y != 0.0f)
					SelectedSuggestion = Row;
			}
			if (bClicked)
			{
				PendingSuggestionText = Item.InsertText;
				bApplySuggestionCompletion = true;
				bReclaimInputFocusNextFrame = true;
				bMoveCursorToEndOnFocus = true;
				bSuppressSuggestions = true;
			}

			if (bSelected && bScrollSuggestionToSelection)
			{
				ImGui::SetScrollHereY(0.5f);
				bScrollSuggestionToSelection = false;
			}

			// 왼쪽 뱃지 색상 (Stat: 라임 그린, CSM: 앰버, CVar: 블루, Cmd: 민트)
			ImU32 BadgeColor = EditorColor::Success;
			if (Item.Badge == "Stat")
				BadgeColor = EditorColor::CategoryGreen;
			else if (Item.Badge == "CSM")
				BadgeColor = EditorColor::CategoryOrange;
			else if (Item.bIsCVar)
				BadgeColor = EditorColor::CategoryBlue;

			if (bSelected)
				DrawList->AddRectFilled(ImVec2(RowMin.x + BadgeWidth, RowMin.y), RowMax, EditorColor::Accent);
			else if (bHovered)
				DrawList->AddRectFilled(ImVec2(RowMin.x + BadgeWidth, RowMin.y), RowMax, EditorColor::BgAccentHover);

			DrawList->AddRectFilled(RowMin, ImVec2(RowMin.x + BadgeWidth, RowMax.y), BadgeColor);

			const ImVec2 BadgeTextSize = ImGui::CalcTextSize(Item.Badge.c_str());
			const ImVec2 BadgeTextPos(
			    RowMin.x + std::max(EditorStyle::Scale(3.0f), (BadgeWidth - BadgeTextSize.x) * 0.5f),
			    RowMin.y + (RowHeight - FontHeight) * 0.5f);
			DrawList->AddText(BadgeTextPos, EditorColor::Ink, Item.Badge.c_str());

			const float LabelX = RowMin.x + BadgeWidth + EditorStyle::Scale(6.0f);
			const float TextY = RowMin.y + (RowHeight - FontHeight) * 0.5f;
			DrawList->AddText(ImVec2(LabelX, TextY), EditorColor::TextPrimary, Item.DisplayText.c_str());

			if (!Item.Hint.empty())
			{
				const ImVec2 LabelSize = ImGui::CalcTextSize(Item.DisplayText.c_str());
				const ImVec2 HintSize = ImGui::CalcTextSize(Item.Hint.c_str());
				const float HintRightX = RowMax.x - EditorStyle::Scale(6.0f) - HintSize.x;
				if (HintRightX > LabelX + LabelSize.x + EditorStyle::Scale(10.0f))
					DrawList->AddText(ImVec2(HintRightX, TextY), EditorColor::TextDisabled, Item.Hint.c_str());
			}

			ImGui::PopID();
		}
	}
	ImGui::End();

	ImGui::PopFont();
	ImGui::PopStyleColor(2);
	ImGui::PopStyleVar(5);
}

FOutputLogPanel::~FOutputLogPanel()
{
	for (const FString& Name : RegisteredCommandNames)
		FConsoleManager::Get().UnregisterConsoleCommand(Name);
}

void FOutputLogPanel::RegisterCommands()
{
	for (const FString& Name : RegisteredCommandNames)
		FConsoleManager::Get().UnregisterConsoleCommand(Name);
	RegisteredCommandNames.Empty();
	AllSuggestions.Empty();

	// 에디터 전용 명령. 런타임 명령(STAT, CSM, r.*, p.*)은 각 시스템 코드가 FAutoConsoleCommand로 등록한다.
	auto Add = [this](const char* Name, const char* Usage, FConsoleCommandDelegate Handler)
	{
		FConsoleManager::Get().RegisterConsoleCommand({Name, Usage, "", std::move(Handler), false});
		RegisteredCommandNames.Add(Name);
	};

	Add("HELP", "HELP", [](const TArray<FString>&, const FString&)
	    {
			FLog::Log(ELogVerbosity::Info, "Commands:");
			for (const FConsoleCommandInfo& Command : FConsoleManager::Get().GetCommands())
				FLog::Log(ELogVerbosity::Info, "- {}", Command.Usage);
			return true; });

	Add("CLEAR", "CLEAR", [this](const TArray<FString>&, const FString&)
	    {
			ClearLog();
			return true; });

	Add("NAV.MOVE", "NAV.MOVE <X> <Y> <Z>", [](const TArray<FString>& Args, const FString&)
	    {
			FVector Goal;
			if (Args.Num() != 4 || !ParseNumber(Args[1], Goal.X) ||
				!ParseNumber(Args[2], Goal.Y) || !ParseNumber(Args[3], Goal.Z))
				return false;

			const FWorldContext* Context = GEditor && GEditor->GetPIEState() == EPIEState::Playing
				? GEditor->GetWorldContextFromType(EWorldType::PIE) : nullptr;
			UWorld* World = Context ? Context->World() : nullptr;
			APlayerController* Controller = World ? World->GetPlayerController() : nullptr;
			if (!Controller)
			{
				FLog::Log(ELogVerbosity::Warning, "[NavMesh] Build Navigation 후 캐릭터로 Play하세요.");
				return true;
			}

			const FNavigationPathResult Result = Controller->MoveToLocation(Goal);
			switch (Result.Status)
			{
			case ENavigationQueryResult::Success:
				FLog::Log(ELogVerbosity::Info, "[NavMesh] 월드 경로 추종 시작: 경로점 {}개.", Result.PathPoints.Num());
				break;
			case ENavigationQueryResult::PartialPath:
			{
				const FVector& End = Result.PathPoints.Last();
				FLog::Log(ELogVerbosity::Info, "[NavMesh] 부분 경로 추종 시작: 도달 가능한 지점 ({:.1f}, {:.1f}, {:.1f})까지 이동합니다.",
					End.X, End.Y, End.Z);
				break;
			}
			case ENavigationQueryResult::NoNavigationData:
				FLog::Log(ELogVerbosity::Warning, "[NavMesh] 내비메시가 없습니다. Play를 종료한 뒤 Build Navigation을 실행하세요.");
				break;
			case ENavigationQueryResult::NoPath:
				FLog::Log(ELogVerbosity::Warning, "[NavMesh] 목적지까지 경로가 없습니다.");
				break;
			case ENavigationQueryResult::Error:
				FLog::Log(ELogVerbosity::Warning, "[NavMesh] 이동 요청 실패: {}", Result.FailedAt);
				break;
			}
			return true;
	    });

	// 레벨 전환. 에디터는 PIE 월드의 TravelURL만 처리하므로 Play 중에만 동작한다.
	Add("OPEN", "OPEN <MapName> [PlayerStartTag]", [](const TArray<FString>& Args, const FString&)
	    {
			if (Args.Num() < 2 || Args.Num() > 3)
				return false;

			const FWorldContext* Context = GEditor && GEditor->GetPIEState() == EPIEState::Playing
				? GEditor->GetWorldContextFromType(EWorldType::PIE) : nullptr;
			UWorld* World = Context ? Context->World() : nullptr;
			if (!World)
			{
				FLog::Log(ELogVerbosity::Warning, "[OpenLevel] Play 중에만 사용할 수 있습니다.");
				return true;
			}

			const FString Tag = Args.Num() == 3 ? Args[2] : FString();
			UGameplayStatics::OpenLevel(World, Args[1], FName(Tag));
			FLog::Log(ELogVerbosity::Info, "[OpenLevel] {} (Tag: {})", Args[1], Tag.empty() ? FString("None") : Tag);
			return true;
	    });

	Add("HISTORY", "HISTORY", [this](const TArray<FString>&, const FString&)
	    {
			const int32 First = std::max(History.Num() - 10, 0);
			for (int32 i = First; i < History.Num(); ++i)
				FLog::Log(ELogVerbosity::Info, "{:03d}: {}", i, History[i]);
			return true; });

	Add("r.shadow.CacheWholeSceneShadows", "r.shadow.CacheWholeSceneShadows [0|1]",
	    [this](const TArray<FString>& Args, const FString&)
	    {
		    if (!EditorSettings)
		    {
			    FLog::Log(ELogVerbosity::Info, "Settings not available");
			    return true;
		    }
		    bool bOn = false;
		    if (!ParseToggle(Args, EditorSettings->bCacheShadows, bOn))
			    return false;
		    EditorSettings->bCacheShadows = bOn;
		    FLog::Log(ELogVerbosity::Info, "r.shadow.CacheWholeSceneShadows = {}", bOn ? 1 : 0);
		    return true;
	    });

	auto AddLandscapeToggle = [&Add](const char* Name, const char* Usage,
	    bool LandscapeRender::FDebugOptions::* Member)
	{
		Add(Name, Usage, [Name, Member](const TArray<FString>& Args, const FString&)
		{
			if (!GCurrentLevelEditingViewportClient)
			{
				FLog::Log(ELogVerbosity::Warning, "Landscape: select a level viewport first.");
				return true;
			}
			int32 ViewIndex = GCurrentLevelEditingViewportClient->GetViewIndex();
			UWorld* World = GCurrentLevelEditingViewportClient->GetWorld();
			if (GEditor && GEditor->GetPIEState() == EPIEState::Playing)
			{
				const auto* Context = GEditor->GetWorldContextFromType(EWorldType::PIE);
				World = Context ? Context->World() : nullptr;
				ViewIndex = 0; // FGameViewportClient::BuildSceneView uses index 0.
			}
			if (!World)
			{
				FLog::Log(ELogVerbosity::Warning, "Landscape: no active world.");
				return true;
			}
			const auto* Scene = &World->GetScene();
			auto Options = LandscapeRender::GetDebugOptions(Scene, ViewIndex);
			bool bOn = false;
			if (Args.Num() == 2 && (EqualsIgnoreCase(Args[1], "on") || EqualsIgnoreCase(Args[1], "off")))
				bOn = EqualsIgnoreCase(Args[1], "on");
			else if (!ParseToggle(Args, Options.*Member, bOn))
				return false;
			Options.*Member = bOn;
			LandscapeRender::SetDebugOptions(Scene, ViewIndex, Options);
			FLog::Log(ELogVerbosity::Info, "{} = {} (View {}, FreezeLOD={}, Morphing={}, EdgeStitching={})",
			    Name, bOn ? 1 : 0, ViewIndex, Options.bFreezeLOD, Options.bMorphing, Options.bEdgeStitching);
			return true;
		});
	};
	AddLandscapeToggle("r.Landscape.FreezeLOD", "r.Landscape.FreezeLOD [0|1|off|on]",
	    &LandscapeRender::FDebugOptions::bFreezeLOD);
	AddLandscapeToggle("r.Landscape.Morphing", "r.Landscape.Morphing [0|1|off|on]",
	    &LandscapeRender::FDebugOptions::bMorphing);
	AddLandscapeToggle("r.Landscape.EdgeStitching", "r.Landscape.EdgeStitching [0|1|off|on]",
	    &LandscapeRender::FDebugOptions::bEdgeStitching);

	// 자동완성 미리보기 항목 등록 (명령 + 자주 쓰는 서브명령 조합)
	RegisterSuggestion("Cmd", "HELP", "HELP", "Show command list");
	RegisterSuggestion("Cmd", "CLEAR", "CLEAR", "Clear output log");
	RegisterSuggestion("Cmd", "HISTORY", "HISTORY", "Show recent commands");
	RegisterSuggestion("Cmd", "OPEN", "OPEN ", "<MapName> [PlayerStartTag] Open level (PIE)");

	RegisterSuggestion("Stat", "FPS", "STAT FPS", "Frame rate overlay");
	RegisterSuggestion("Stat", "MEMORY", "STAT MEMORY", "Memory usage overlay");
	RegisterSuggestion("Stat", "PROFILE", "STAT PROFILE", "CPU/GPU profiler overlay");
	RegisterSuggestion("Stat", "LIGHT", "STAT LIGHT", "Lighting stats overlay");
	RegisterSuggestion("Stat", "DECAL", "STAT DECAL", "Decal stats overlay");
	RegisterSuggestion("Stat", "SKINNING", "STAT SKINNING", "Skeletal skinning overlay");
	RegisterSuggestion("Stat", "SLICING", "STAT SLICING", "Mesh slicing breakdown overlay");
	RegisterSuggestion("Stat", "ALL", "STAT ALL", "Enable all stat overlays");
	RegisterSuggestion("Stat", "NONE", "STAT NONE", "Hide all stat overlays");

	RegisterSuggestion("CSM", "Count", "CSM Count ", "<1-4>");
	RegisterSuggestion("CSM", "LogRatio", "CSM LogRatio ", "<0.0-1.0>");

	RegisterSuggestion("CVar", "r.shadow.CacheWholeSceneShadows", "r.shadow.CacheWholeSceneShadows", "[0|1]", true);
	RegisterSuggestion("CVar", "r.GPUSkinning", "r.GPUSkinning", "[0|1]", true);
	RegisterSuggestion("CVar", "r.Landscape.FreezeLOD", "r.Landscape.FreezeLOD", "[0|1] Freeze continuous LODs in the active viewport", true);
	RegisterSuggestion("CVar", "r.Landscape.Morphing", "r.Landscape.Morphing", "[0|1] Toggle LOD transition morphing", true);
	RegisterSuggestion("CVar", "r.Landscape.EdgeStitching", "r.Landscape.EdgeStitching", "[0|1] Toggle neighbor edge correction", true);
	RegisterSuggestion("CVar", "r.Skinning.ForceUpdate", "r.Skinning.ForceUpdate", "[0|1]", true);
	RegisterSuggestion("CVar", "p.LogBursts", "p.LogBursts", "[0|1] Log each particle burst", true);
	RegisterSuggestion("CVar", "p.ShowLOD", "p.ShowLOD", "[0|1] Draw LOD distance spheres for all particles", true);
	RegisterSuggestion("Cmd", "p.LODInfo", "p.LODInfo", "Print LOD, camera distance, particle count");
	RegisterSuggestion("CVar", "p.LogEvents", "p.LogEvents", "[0|1] Log particle event counts (needs EventGenerator)", true);
	RegisterSuggestion("CVar", "p.ShowCollisions", "p.ShowCollisions", "[0|1] Draw particle collision points and normals", true);
	RegisterSuggestion("Cmd", "p.BindCollide log", "p.BindCollide log", "Log OnParticleCollide callbacks");
	RegisterSuggestion("Cmd", "p.BindCollide clear-template", "p.BindCollide clear-template", "SetTemplate(nullptr) inside the callback");
	RegisterSuggestion("Cmd", "p.BindCollide off", "p.BindCollide off", "Remove test callbacks");
	RegisterSuggestion("Cmd", "p.Freeze 1", "p.Freeze 1", "Freeze all live particles in place");
	RegisterSuggestion("Cmd", "p.Freeze 0", "p.Freeze 0", "Unfreeze all live particles");
	RegisterSuggestion("Cmd", "p.Particles Activate", "p.Particles Activate", "Activate all particle components");
	RegisterSuggestion("Cmd", "p.Particles Deactivate", "p.Particles Deactivate", "Stop spawning on all particle components");

	// 위 목록에 없는 등록 명령도 자동완성에 나오게 한다 (새로 추가한 런타임 명령 등).
	for (const FConsoleCommandInfo& Command : FConsoleManager::Get().GetCommands())
	{
		const bool bListed = std::any_of(AllSuggestions.begin(), AllSuggestions.end(),
		                                 [&](const FConsoleSuggestion& Item)
		                                 { return EqualsIgnoreCase(Item.InsertText, Command.Name.c_str()); });
		if (!bListed)
			RegisterSuggestion(Command.bIsVariable ? "CVar" : "Cmd", Command.Name.c_str(), Command.Name.c_str(),
			                   Command.Help.c_str(), Command.bIsVariable);
	}
}

void FOutputLogPanel::AddToHistory(const FString& CommandLine)
{
	HistoryPos = -1;
	for (int32 i = History.Num() - 1; i >= 0; --i)
	{
		if (History[i] == CommandLine)
		{
			History.RemoveAt(i, 1);
			break;
		}
	}
	History.Add(CommandLine);
}

void FOutputLogPanel::OnLog(ELogVerbosity Verbosity, const FString& Message)
{
	FLogData LogData;
	LogData.Verbosity = Verbosity;
	LogData.message = Message;
	Items.Add(LogData);
	ScrollToBottom = true;
}
