#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"
#include "Editor/Details/DetailCustomization.h"
#include "Editor/Details/PropertyEditSession.h"
#include "Editor/KurisuEd/Editor.h"
#include "Editor/Viewports/LevelEditorViewport.h"

#include "Asset/AssetManager.h"
#include "Core/EngineLog.h"
#include "Core/Misc/Paths.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCamera.h"
#include "Render/Texture2D.h"

#include <commdlg.h>
#include <algorithm>
#include <filesystem>

namespace
{
namespace fs = std::filesystem;

bool PickPhotoAssetOutputFile(const FString& CurrentAssetPath, FString& OutNormalizedPath)
{
	wchar_t Buffer[MAX_PATH] = {};
	const fs::path CurrentDisk = PhotoAsset::ResolveDiskPath(CurrentAssetPath);
	if (!CurrentDisk.empty())
		wcsncpy_s(Buffer, CurrentDisk.filename().c_str(), _TRUNCATE);
	else
		wcsncpy_s(Buffer, L"NewPhoto.kphoto", _TRUNCATE);

	std::error_code Ec;
	fs::path DefaultDir = !CurrentDisk.empty() && !CurrentDisk.parent_path().empty()
		? CurrentDisk.parent_path()
		: (FPaths::ProjectContentDir() / L"PhotoPuzzle");
	DefaultDir = fs::absolute(DefaultDir, Ec);
	fs::create_directories(DefaultDir, Ec);
	const std::wstring InitialDir = DefaultDir.wstring();

	OPENFILENAMEW Dialog = {};
	Dialog.lStructSize = sizeof(Dialog);
	Dialog.hwndOwner = GetActiveWindow();
	Dialog.lpstrFile = Buffer;
	Dialog.nMaxFile = static_cast<DWORD>(std::size(Buffer));
	Dialog.lpstrFilter = L"Kurisu Photo Asset (*.kphoto)\0*.kphoto\0";
	Dialog.lpstrDefExt = L"kphoto";
	Dialog.lpstrInitialDir = InitialDir.c_str();
	Dialog.lpstrTitle = L"Select Output .kphoto Path";
	Dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

	if (!GetSaveFileNameW(&Dialog))
		return false;

	OutNormalizedPath = PhotoAsset::NormalizeAssetPath(FPaths::ToUtf8(Buffer));
	return !OutNormalizedPath.empty();
}

void DrawPngPreview(const char* HeaderLabel, const FString& AssetRelativePath)
{
	if (AssetRelativePath.empty())
	{
		ImGui::TextDisabled("%s: (none)", HeaderLabel);
		return;
	}

	std::error_code Ec;
	const fs::path DiskPath = PhotoAsset::ResolveDiskPath(AssetRelativePath);
	if (DiskPath.empty() || !fs::exists(DiskPath, Ec))
	{
		ImGui::TextDisabled("%s: not baked yet", HeaderLabel);
		return;
	}

	UTexture2D* Tex = UAssetManager::Get().LoadTexture(AssetRelativePath, false);
	if (!Tex || !Tex->GetResource() || !Tex->GetResource()->GetSRV())
	{
		ImGui::TextDisabled("%s: failed to load preview", HeaderLabel);
		return;
	}

	const uint32 TexW = Tex->GetWidth();
	const uint32 TexH = Tex->GetHeight();
	if (TexW == 0 || TexH == 0)
		return;

	const float AvailW = std::max(ImGui::GetContentRegionAvail().x, 64.0f);
	const float Aspect = static_cast<float>(TexW) / static_cast<float>(TexH);
	float DrawW = std::min(AvailW, 320.0f);
	float DrawH = DrawW / Aspect;
	const float MaxH = 220.0f;
	if (DrawH > MaxH)
	{
		DrawH = MaxH;
		DrawW = DrawH * Aspect;
	}

	ImGui::Text("%s (%ux%u)", HeaderLabel, TexW, TexH);
	ImGui::Image(reinterpret_cast<ImTextureID>(Tex->GetResource()->GetSRV()), ImVec2(DrawW, DrawH));
}

class FPhotoCaptureCameraCustomization final : public IDetailCustomization
{
public:
	void CustomizeDetails(const TArray<UObject*>& Objects, ImFont*) override
	{
		if (Objects.Num() != 1)
			return;
		auto* Camera = Cast<APhotoCaptureCameraActor>(Objects[0]);
		if (!Camera)
			return;

		if (!ImGui::CollapsingHeader("Photo Capture Camera", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		const FString NormalizedAsset = Camera->GetNormalizedOutputAssetPath();
		const FString ThumbPath = Camera->GetDerivedThumbnailPath();
		const FString BackdropPath = Camera->GetDerivedBackdropTexturePath();
		uint32 CapW = 0, CapH = 0;
		Camera->GetCaptureResolution(CapW, CapH);

		if (DetailsPrivate::BeginPropertyGridTable("PhotoCaptureCameraInfo"))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DetailsPrivate::DrawPropertyGridLabel("Output .kphoto");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::Button("Browse..."))
			{
				FString Picked;
				if (PickPhotoAssetOutputFile(NormalizedAsset, Picked))
				{
					FScopedPropertyEdit Change;
					Camera->OutputAssetPath = Picked;
				}
			}
			ImGui::SameLine();
			ImGui::TextWrapped("%s", NormalizedAsset.empty() ? "(empty)" : NormalizedAsset.c_str());

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DetailsPrivate::DrawPropertyGridLabel("Derived Thumbnail");
			ImGui::TableSetColumnIndex(1);
			ImGui::TextWrapped("%s", ThumbPath.empty() ? "(none)" : ThumbPath.c_str());

			if (Camera->bIncludeBackdrop)
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				DetailsPrivate::DrawPropertyGridLabel("Derived Backdrop");
				ImGui::TableSetColumnIndex(1);
				ImGui::TextWrapped("%s", BackdropPath.empty() ? "(none)" : BackdropPath.c_str());
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DetailsPrivate::DrawPropertyGridLabel("Cropped VFOV / Aspect");
			ImGui::TableSetColumnIndex(1);
			ImGui::Text("%.2f deg | %.3f (%ux%u px)",
				Camera->GetCroppedVerticalFovDeg(), Camera->GetEffectiveAspect(), CapW, CapH);

			DetailsPrivate::EndPropertyGridTable();
		}

		FLevelEditorViewportClient* ActiveClient = GCurrentLevelEditingViewportClient;
		const bool bCanSnap = ActiveClient != nullptr;
		const bool bIsPlaying = GEditor && GEditor->IsPlaying();
		const bool bCanBake = !NormalizedAsset.empty() && Camera->GetWorld() != nullptr && !bIsPlaying;

		ImGui::BeginDisabled(!bCanSnap);
		if (ImGui::Button("Snap to Editor Viewport"))
		{
			if (USceneComponent* Root = Camera->GetRootComponent())
			{
				TArray<UObject*> RootTargets;
				RootTargets.Add(Root);
				FScopedPropertyEdit Change(RootTargets, nullptr);
				Camera->SnapToView(ActiveClient->GetViewLocation(), ActiveClient->GetViewRotation());
			}
		}
		ImGui::EndDisabled();

		ImGui::SameLine();
		ImGui::BeginDisabled(!bCanBake);
		if (ImGui::Button("Bake Photo"))
		{
			FString Error;
			const FSceneRenderOptions* BaseOptions = ActiveClient ? &ActiveClient->GetEngineShowFlags() : nullptr;
			if (Camera->BakePhoto(&Error, BaseOptions))
				KRS_LOG(Info, "[PhotoCaptureCamera] {}", Camera->GetLastBakeStatus());
			else
				KRS_LOG(Warning, "[PhotoCaptureCamera] {}", Error);
		}
		ImGui::EndDisabled();

		if (!Camera->GetLastBakeStatus().empty())
		{
			const ImVec4 Color = Camera->WasLastBakeSuccess()
				? EditorColor::ToVec4(EditorColor::Success)
				: EditorColor::ToVec4(EditorColor::Error);
			ImGui::TextColored(Color, "%s", Camera->GetLastBakeStatus().c_str());
		}

		ImGui::Separator();
		DrawPngPreview("Baked Thumbnail", ThumbPath);
		if (Camera->bIncludeBackdrop)
		{
			ImGui::Spacing();
			DrawPngPreview("Baked Backdrop", BackdropPath);
		}
	}
};
}

namespace DetailsPrivate
{
	void RegisterPhotoPuzzleDetailCustomizations()
	{
		FDetailCustomizationRegistry::RegisterCustomClassLayout(
			APhotoCaptureCameraActor::StaticClass(),
			std::make_unique<FPhotoCaptureCameraCustomization>());
	}
}
