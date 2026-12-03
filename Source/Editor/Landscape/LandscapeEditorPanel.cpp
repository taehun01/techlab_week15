#include "EnginePCH.h"
#include "LandscapeEditorPanel.h"
#include "Landscape/Landscape.h"
#include "Landscape/LandscapeComponent.h"
#include "Landscape/LandscapeFileFormatPng.h"
#include "Asset/AssetManager.h"
#include "Render/Material.h"
#include "Render/LineBatcher.h"
#include "Engine/World.h"
#include "Engine/Level.h"
#include "Core/Misc/Paths.h"
#include <commdlg.h>
#include <cmath>
#include <algorithm>

bool FLandscapeEditorPanel::GetSize(int32& X, int32& Y) const
{
	const int64 Q = GetConfig().GetComponentSizeQuads();
	const int64 SX = Q * Counts[0] + 1, SY = Q * Counts[1] + 1;
	if (Counts[0] < 1 || Counts[1] < 1 || SX > 16384 || SY > 16384) return false;
	X = int32(SX); Y = int32(SY);
	if (!ALandscapeProxy::ValidateSize(X, Y, GetConfig())) return false;
	if (bImportMode && (!Imported.IsValid() || Imported.SizeX != X || Imported.SizeY != Y)) return false;
	for (int I = 0; I < 3; ++I)
		if (!std::isfinite(Location[I]) || !std::isfinite(Scale[I]) || Scale[I] <= 0) return false;
	return true;
}

void FLandscapeEditorPanel::PickHeightmap()
{
	wchar_t Path[32768] = {};
	OPENFILENAMEW Dialog{};
	Dialog.lStructSize = sizeof(Dialog);
	Dialog.hwndOwner = GetActiveWindow();
	Dialog.lpstrFile = Path; Dialog.nMaxFile = DWORD(std::size(Path));
	Dialog.lpstrFilter = L"16-bit grayscale PNG (*.png)\0*.png\0";
	Dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
	if (!GetOpenFileNameW(&Dialog)) return;
	Filename = FPaths::ToUtf8(std::filesystem::path(Path));
	// Never associate a failed new filename with the previous heightfield.
	Imported = {};
	if (!LandscapeFileFormatPng::Import(Filename, Imported))
	{
		Status = "Cannot import: use a 16-bit, single-channel PNG (up to 4194304 samples / 64 MiB).";
		return;
	}
	FitToData();
}

void FLandscapeEditorPanel::FitToData()
{
	if (!Imported.IsValid()) { Status = "Choose a valid heightmap first."; return; }
	// Prefer the user's current configuration, then larger sections with fewer components.
	for (int32 Pass = -1; Pass < 12; ++Pass)
	{
		const int32 S = Pass < 0 ? SizeIndex : 5 - Pass / 2;
		const int32 N = Pass < 0 ? SubsectionIndex : Pass % 2;
		FLandscapeGridConfig Config{(1 << (S + 3)) - 1, N + 1};
		if (!ALandscapeProxy::ValidateSize(Imported.SizeX, Imported.SizeY, Config)) continue;
		SizeIndex = S; SubsectionIndex = N;
		Counts[0] = (Imported.SizeX - 1) / Config.GetComponentSizeQuads();
		Counts[1] = (Imported.SizeY - 1) / Config.GetComponentSizeQuads();
		Status = "Heightmap loaded. Original resolution is preserved.";
		return;
	}
	Status = "No supported grid fits this resolution within the component limit. No resampling is performed.";
}

void FLandscapeEditorPanel::CreateLandscape()
{
	UWorld* World = GetWorld ? GetWorld() : nullptr;
	int32 X = 0, Y = 0;
	if (!World || !CanEdit || !CanEdit() || !GetSize(X, Y)) return;
	UMaterial* Material = MaterialPath.empty() ? nullptr : UAssetManager::GetAssetByPath<UMaterial>(MaterialPath);
	if (!MaterialPath.empty() && !Material) { Status = "Selected material is unavailable."; return; }
	if (Material && (Material->MaterialDomain != EMaterialDomain::Surface || Material->IsTranslucent()))
	{ Status = "Choose an opaque or masked Surface material."; return; }
	FLandscapeHeightfieldData Data;
	if (bImportMode) Data = Imported;
	else
	{
		Data.SizeX = X; Data.SizeY = Y; Data.Heights.SetNum(X * Y);
		for (int32 Row = 0; Row < Y; ++Row)
			for (int32 Col = 0; Col < X; ++Col)
			{
				const int32 Offset = HeightPattern == 1 ? Col * 16 : HeightPattern == 2 ? int32(1800.0f * std::sin(Col * 0.11f) * std::cos(Row * 0.09f)) : 0;
				Data.Heights[Row * X + Col] = uint16(std::clamp(32768 + Offset, 0, 65535));
			}
	}
	if (bImportMode && bFlipY)
		for (int32 Row = 0; Row < Y / 2; ++Row)
			for (int32 Col = 0; Col < X; ++Col)
				std::swap(Data.Heights[Row * X + Col], Data.Heights[(Y - 1 - Row) * X + Col]);
	ALandscape* Actor = World->SpawnActor<ALandscape>();
	if (!Actor) { Status = "Could not create Landscape actor."; return; }
	auto* Root = Actor->GetRootComponent();
	Root->SetMobility(EComponentMobility::Static);
	Root->SetRelativeLocation(FVector(Location[0], Location[1], Location[2]));
	Root->SetRelativeScale3D(FVector(Scale[0], Scale[1], Scale[2]));
	Actor->SetLandscapeMaterial(Material);
	if (!Actor->Initialize(Data, GetConfig()))
	{
		World->DestroyActor(Actor);
		Status = "Landscape creation failed. See Output Log.";
		return;
	}
	int32 Index = 0;
	for (auto* C : Actor->GetLandscapeComponents())
		C->SetForcedLOD(bMixedLOD ? ((Index++ % 2) ? GetConfig().GetNumLODs() - 1 : 0) : ForcedLOD);
	if (OnCreated) OnCreated(Actor);
	Status = "Landscape created.";
	bPreview = false;
}

void FLandscapeEditorPanel::DrawPreview(UWorld* World) const
{
	int32 X = 0, Y = 0;
	if (!IsOpen() || !bPreview || !World || !World->LineBatcher || !CanEdit || !CanEdit() || !GetSize(X, Y)) return;
	const FVector Origin(Location[0], Location[1], Location[2]);
	const float Q = float(GetConfig().GetComponentSizeQuads());
	const FVector4 Color(0.2f, 0.9f, 0.35f, 1.0f);
	for (int32 I = 0; I <= Counts[0]; ++I)
	{
		const FVector A = Origin + FVector(I * Q * Scale[0], 0, 0);
		World->LineBatcher->AddLine(A, A + FVector(0, (Y - 1) * Scale[1], 0), Color);
	}
	for (int32 I = 0; I <= Counts[1]; ++I)
	{
		const FVector A = Origin + FVector(0, I * Q * Scale[1], 0);
		World->LineBatcher->AddLine(A, A + FVector((X - 1) * Scale[0], 0, 0), Color);
	}
}

void FLandscapeEditorPanel::OnRender()
{
	if (bFocusRequested)
	{
		ImGui::SetNextWindowFocus();
		// On first open, dock alongside the level viewport without resetting existing panels.
		const ImGuiWindow* Existing = ImGui::FindWindowByName("Landscape");
		if (!Existing || !Existing->DockId)
		{
			const ImGuiID DockSpace = ImHashStr("EngineDockingSpace", 0, ImHashStr("DockingSpace"));
			if (auto* Central = ImGui::DockBuilderGetCentralNode(DockSpace))
			{
				const float Ratio = std::clamp(EditorStyle::Scale(370.0f) / Central->Size.x, 0.2f, 0.45f);
				const ImGuiID Left = ImGui::DockBuilderSplitNode(Central->ID, ImGuiDir_Left, Ratio, nullptr, nullptr);
				ImGui::DockBuilderDockWindow("Landscape", Left);
				ImGui::DockBuilderFinish(DockSpace);
			}
		}
		bFocusRequested = false;
	}
	ImGui::SetNextWindowSize(ImVec2(390, 680), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Landscape", GetOpenFlag())) { ImGui::End(); return; }
	bFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	const bool bEnabled = CanEdit && CanEdit() && GetWorld && GetWorld();
	ImGui::BeginDisabled(!bEnabled);
	EditorStyle::PushSelectedButton(true);
	ImGui::Button("Manage");
	EditorStyle::PopSelectedButton(true);
	ImGui::SameLine();
	ImGui::BeginDisabled();
	ImGui::Button("Sculpt");
	ImGui::EndDisabled();
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Sculpt tools are not implemented yet.");
	ImGui::SameLine();
	ImGui::BeginDisabled();
	ImGui::Button("Paint");
	ImGui::EndDisabled();
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Paint tools are not implemented yet.");
	ImGui::SeparatorText("New Landscape");
	if (ImGui::RadioButton("Create New", !bImportMode)) { bImportMode = false; Status.clear(); }
	ImGui::SameLine();
	if (ImGui::RadioButton("Import from File", bImportMode)) { bImportMode = true; Status.clear(); }
	ImGui::SeparatorText("Heightmap");
	if (bImportMode)
	{
		if (ImGui::Button("Choose PNG...")) PickHeightmap();
		ImGui::TextWrapped("%s", Filename.empty() ? "16-bit grayscale PNG" : Filename.c_str());
		if (Imported.IsValid()) ImGui::Text("File resolution: %d x %d", Imported.SizeX, Imported.SizeY);
		ImGui::Checkbox("Flip Y", &bFlipY);
		if (ImGui::Button("Fit Grid to Data")) FitToData();
	}
	else ImGui::TextUnformatted(HeightPattern == 0 ? "Flat surface at local height 0." : "Procedural debug height pattern.");
	ImGui::SeparatorText("Material");
	ImGui::SetNextItemWidth(-FLT_MIN);
	if (ImGui::BeginCombo("##Material", MaterialPath.empty() ? "DefaultMaterial" : MaterialPath.c_str()))
	{
		if (ImGui::Selectable("DefaultMaterial", MaterialPath.empty())) MaterialPath.clear();
		for (const auto& Path : UAssetManager::GetAllMaterialAssetPaths())
			if (ImGui::Selectable(Path.c_str(), Path == MaterialPath)) MaterialPath = Path;
		ImGui::EndCombo();
	}
	ImGui::SeparatorText("Transform");
	if (ImGui::BeginTable("TransformFields", 2, ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn("Name", 0, 0.38f); ImGui::TableSetupColumn("Value", 0, 0.62f);
		ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextUnformatted("Location");
		ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-FLT_MIN); ImGui::InputFloat3("##Location", Location);
		ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextUnformatted("Scale");
		ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-FLT_MIN); ImGui::InputFloat3("##Scale", Scale);
		ImGui::EndTable();
	}
	ImGui::TextWrapped("Origin: first sample (corner). Rotation: 0 for heightfield collision. Scale must be positive.");
	ImGui::SeparatorText("Grid");
	if (ImGui::BeginTable("GridFields", 2, ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn("Name", 0, 0.46f); ImGui::TableSetupColumn("Value", 0, 0.54f);
		ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextWrapped("Section quads");
		ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::Combo("##SectionQuads", &SizeIndex, "7\0" "15\0" "31\0" "63\0" "127\0" "255\0");
		ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextWrapped("Sections per component");
		ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::Combo("##Sections", &SubsectionIndex, "1 x 1\0" "2 x 2\0");
		ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextWrapped("Components X / Y");
		ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-FLT_MIN); ImGui::InputInt2("##Counts", Counts);
		ImGui::EndTable();
	}
	const int64 Q = GetConfig().GetComponentSizeQuads();
	ImGui::Text("Resolution: %lld x %lld", Q * Counts[0] + 1, Q * Counts[1] + 1);
	ImGui::Text("Total components: %lld", int64(Counts[0]) * Counts[1]);
	ImGui::Text("World size: %.1f x %.1f", double(Q * Counts[0]) * Scale[0], double(Q * Counts[1]) * Scale[1]);
	ImGui::TextDisabled("Limits: 4194304 samples, 1024 components.");
	ImGui::Checkbox("Preview component grid", &bPreview);
	int32 X = 0, Y = 0;
	const bool bValid = GetSize(X, Y);
	if (!bValid) ImGui::TextWrapped("Invalid grid, transform, or resolution mismatch. Import requires an exact fit.");
	ImGui::BeginDisabled(!bValid);
	if (ImGui::Button(bImportMode ? "Import Landscape" : "Create Landscape")) CreateLandscape();
	ImGui::EndDisabled();
	if (ImGui::CollapsingHeader("Debug"))
	{
		ImGui::BeginDisabled(bImportMode);
		ImGui::Combo("Height pattern", &HeightPattern, "Flat\0Slope\0Hills\0");
		ImGui::EndDisabled();
		ImGui::SliderInt("Forced LOD", &ForcedLOD, -1, 7);
		ImGui::TextDisabled("-1: automatic distance selection");
		ImGui::Checkbox("Alternate LOD 0 / coarsest", &bMixedLOD);
		if (ImGui::Button("Apply LOD to Existing Landscapes"))
			for (auto* Level : GetWorld()->GetLevels())
				for (auto* A : Level->GetActors())
					if (auto* L = Cast<ALandscapeProxy>(A))
					{
						int32 Index = 0;
						for (auto* C : L->GetLandscapeComponents())
							C->SetForcedLOD(bMixedLOD ? ((Index++ % 2) ? L->GetGridConfig().GetNumLODs() - 1 : 0) : ForcedLOD);
					}
	}
	ImGui::EndDisabled();
	if (!bEnabled) ImGui::TextWrapped("Landscape creation is available in the editor world outside Play mode.");
	if (!Status.empty()) ImGui::TextWrapped("%s", Status.c_str());
	ImGui::End();
}
