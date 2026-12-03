#pragma once
#include "Editor/EditorUI/EditorPanel.h"
#include "Landscape/LandscapeDataAccess.h"
#include "Landscape/LandscapeRender.h"
class UWorld;
class AActor;

class FLandscapeEditorPanel : public IEditorPanel
{
public:
	bool Init() override { SetOpen(false); bFocusRequested = true; return true; }
	void Tick(float) override {}
	void OnRender() override;
	const char* GetPanelName() const override { return "Landscape"; }
	bool IsFocused() const override { return bFocused; }
	void SetBindings(std::function<UWorld*()> InWorld, std::function<bool()> InCanEdit, std::function<void(AActor*)> InCreated)
	{ GetWorld = std::move(InWorld); CanEdit = std::move(InCanEdit); OnCreated = std::move(InCreated); }
	void Open() { SetOpen(true); bFocusRequested = true; }
	void OpenImport() { bImportMode = true; Status.clear(); Open(); }
	void DrawPreview(UWorld* World) const;
private:
	void PickHeightmap();
	void FitToData();
	void CreateLandscape();
	bool GetSize(int32& X, int32& Y) const;
	FLandscapeGridConfig GetConfig() const { return {(1 << (SizeIndex + 3)) - 1, SubsectionIndex + 1}; }
	std::function<UWorld*()> GetWorld;
	std::function<bool()> CanEdit;
	std::function<void(AActor*)> OnCreated;
	FLandscapeHeightfieldData Imported;
	FString Filename, MaterialPath, Status;
	int32 HeightPattern = 0, ForcedLOD = -1;
	bool bMixedLOD = false;
	int32 SizeIndex = 3, SubsectionIndex = 0, Counts[2] = {2, 2};
	float Location[3] = {0, 0, 0}, Scale[3] = {100, 100, 100};
	bool bImportMode = false, bFlipY = false, bFocused = false, bFocusRequested = false, bPreview = true;
};
