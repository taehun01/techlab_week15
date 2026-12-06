#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"
#include "Editor/Details/DetailCustomization.h"
#include "Editor/Details/PropertyEditSession.h"
#include "Editor/AssetEditor/FPreviewScene.h"
#include "Editor/KurisuEd/Editor.h"
#include "Editor/Viewports/LevelEditorViewport.h"

#include "Asset/AssetManager.h"
#include "Components/StaticMeshComponent.h"
#include "Core/EngineLog.h"
#include "Core/Misc/Paths.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "GameFramework/Actor/AmbientLightActor.h"
#include "GameFramework/Actor/DirectionalLightActor.h"
#include "GameFramework/Actor/ExponentialHeightFogActor.h"
#include "GameFramework/Actor/SkySphereActor.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCamera.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCameraMath.h"
#include "Gameplay/PhotoPuzzle/PhotoInteraction.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "Launch/LaunchEngineLoop.h"
#include "Render/Material.h"
#include "Render/RenderCommand.h"
#include "Render/RenderDevice.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderData.h"
#include "Render/SceneRenderOptions.h"
#include "Render/SceneRenderer.h"
#include "Render/SceneView.h"
#include "Render/SceneViewTargets.h"
#include "Render/Texture2D.h"

#include <commdlg.h>
#include <algorithm>
#include <filesystem>

namespace
{
namespace fs = std::filesystem;

struct FScopedRenderTargetBackup
{
	explicit FScopedRenderTargetBackup(ID3D11DeviceContext* InContext)
		: Context(InContext)
	{
		if (!Context)
			return;
		Context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, Rtvs, &Dsv);
		Context->RSGetViewports(&ViewportCount, Viewports);
	}

	~FScopedRenderTargetBackup()
	{
		if (!Context)
			return;
		Context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, Rtvs, Dsv);
		if (ViewportCount > 0)
			Context->RSSetViewports(ViewportCount, Viewports);
		for (ID3D11RenderTargetView* Rtv : Rtvs)
		{
			if (Rtv)
				Rtv->Release();
		}
		if (Dsv)
			Dsv->Release();
	}

	ID3D11DeviceContext* Context = nullptr;
	ID3D11RenderTargetView* Rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
	ID3D11DepthStencilView* Dsv = nullptr;
	D3D11_VIEWPORT Viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
	UINT ViewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
};

struct FScopedPreviewScene
{
	FPreviewScene Scene;
	bool bInitialized = false;

	bool Initialize(UEditorEngine* Engine)
	{
		bInitialized = Scene.Initialize(Engine);
		return bInitialized;
	}

	~FScopedPreviewScene()
	{
		if (bInitialized)
			Scene.Release();
	}
};

bool PickPhotoAssetFile(bool bSave, const FString& CurrentAssetPath, FString& OutNormalizedPath)
{
	wchar_t Buffer[MAX_PATH] = {};
	const fs::path CurrentDisk = PhotoAsset::ResolveDiskPath(CurrentAssetPath);
	if (!CurrentDisk.empty())
		wcsncpy_s(Buffer, CurrentDisk.filename().c_str(), _TRUNCATE);
	else if (bSave)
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
	Dialog.lpstrTitle = bSave ? L"Select Output .kphoto Path" : L"Select .kphoto Photo Asset";
	Dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (bSave ? 0 : OFN_FILEMUSTEXIST);

	if (!(bSave ? GetSaveFileNameW(&Dialog) : GetOpenFileNameW(&Dialog)))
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

void DrawBakeStatusText(bool bSuccess, const FString& Status)
{
	if (Status.empty())
		return;
	const ImVec4 Color = bSuccess
		? EditorColor::ToVec4(EditorColor::Success)
		: EditorColor::ToVec4(EditorColor::Error);
	ImGui::TextColored(Color, "%s", Status.c_str());
}

void DrawPathRow(const char* Label, const FString& Path, const char* FallbackText)
{
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	DetailsPrivate::DrawPropertyGridLabel(Label);
	ImGui::TableSetColumnIndex(1);
	ImGui::TextWrapped("%s", Path.empty() ? FallbackText : Path.c_str());
}

TUniquePtr<UStaticMesh> BuildPreviewStaticMesh(FStaticMeshData Data, const TArray<UMaterial*>& Materials, int32 CutSlot)
{
	if (Data.Vertices.IsEmpty() || Data.Indices.IsEmpty())
		return nullptr;

	auto Vertices = RenderCommand::CreateStaticVertexBuffer(Data.Vertices.GetData(),
		sizeof(FVertex) * static_cast<uint32>(Data.Vertices.Num()), sizeof(FVertex));
	auto Indices = RenderCommand::CreateStaticIndexBuffer(Data.Indices.GetData(), Data.Indices.Num());
	if (!Vertices || !Indices)
		return nullptr;

	TUniquePtr<UStaticMesh> Mesh(NewObject<UStaticMesh>());
	Mesh->MeshData = std::move(Data);
	Mesh->VertexBuffer = std::move(Vertices);
	Mesh->IndexBuffer = std::move(Indices);
	Mesh->Materials = Materials;
	Mesh->Materials.SetNum(Mesh->MeshData.MaterialSlots.Num());

	UMaterial* FallbackMat = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	for (int32 Slot = 0; Slot < Mesh->Materials.Num(); ++Slot)
	{
		if (!Mesh->Materials[Slot])
			Mesh->Materials[Slot] = FallbackMat;
	}
	if (CutSlot != INDEX_NONE && CutSlot < Mesh->Materials.Num() && !Mesh->Materials.IsEmpty())
		Mesh->Materials[CutSlot] = Mesh->Materials[0];
	Mesh->RebuildRenderData();
	return Mesh;
}

FSceneRenderOptions BuildCleanPreviewCaptureOptions(const FSceneRenderOptions* BaseRenderOptions)
{
	FSceneRenderOptions Options{};
	if (BaseRenderOptions)
		Options = *BaseRenderOptions;
	else
		Options.LightingModel = ELightingModel::Phong;

	Options.ExposureCompensation = 0.0f;
	Options.bGammaCorrection = true;
	Options.DisplayGamma = 2.2f;
	Options.bCacheShadows = false;
	Options.ShowFlags.EyeAdaptation = false;
	Options.ShowFlags.Vignette = false;
	Options.ShowFlags.CameraOverlay = false;
	Options.ShowFlags.DepthOfField = false;
	Options.ShowFlags.LensFlares = false;
	Options.ShowFlags.Grid = false;
	Options.ShowFlags.Bounds = false;
	Options.ShowFlags.PhysicsBodies = false;
	Options.ShowFlags.PhysicsConstraints = false;
	Options.ShowFlags.NavMesh = false;
	Options.ShowFlags.VisualizeSceneDepth = false;
	Options.ShowFlags.VisualizeCascades = false;
	Options.ShowFlags.VisualizeWorldNormal = false;
	Options.ShowFlags.VisualizeLightCulling = false;
	Options.ShowFlags.VisualizeDepthOfField = false;
	return Options;
}

bool RenderPreviewWorldToPng(
	UWorld* PreviewWorld,
	FRenderer* Renderer,
	const FSceneView& SceneView,
	uint32 Width,
	uint32 Height,
	const FSceneRenderOptions& Options,
	const fs::path& DiskPath)
{
	if (!PreviewWorld || !Renderer || Width == 0 || Height == 0 || DiskPath.empty())
		return false;

	ID3D11DeviceContext* Context = FRenderDevice::Get() ? FRenderDevice::Get()->GetContext() : nullptr;
	FScopedRenderTargetBackup TargetBackup(Context);

	FSceneViewTargets TempTargets;
	FSceneRenderData TempRenderData;
	if (!TempTargets.Resize(Width, Height))
		return false;

	FSceneRenderer SceneRenderer(PreviewWorld, SceneView, TempRenderData);
	SceneRenderer.InitViews(Renderer, Options);
	if (!SceneRenderer.Render(Renderer, TempTargets, Options))
		return false;

	FTexture2D* RenderedColor = TempTargets.GetFrontSceneColor();
	return RenderedColor && FPhotoCapture::SaveTextureToPng(RenderedColor, DiskPath, nullptr);
}

bool BakeThumbnailFromPhotoAsset(
	const FString& RawAssetPath,
	UWorld* SourceEditorWorld,
	const FSceneRenderOptions* BaseRenderOptions,
	FString& OutStatus,
	int32 CaptureWidth = 1024)
{
	const FString AssetPath = PhotoAsset::NormalizeAssetPath(RawAssetPath);
	if (AssetPath.empty())
	{
		OutStatus = "Bake failed - PhotoAssetPath is empty";
		return false;
	}
	if (!GEditor)
	{
		OutStatus = "Bake failed - Editor unavailable";
		return false;
	}
	FRenderer* Renderer = GEditor->GetEngineLoop().GetRenderer();
	if (!Renderer)
	{
		OutStatus = "Bake failed - Renderer unavailable";
		return false;
	}

	FPhotoAssetData Asset;
	FString LoadError;
	if (!PhotoAsset::LoadFromFile(AssetPath, Asset, &LoadError))
	{
		OutStatus = LoadError.empty() ? "Bake failed - could not load .kphoto" : ("Bake failed - " + LoadError);
		return false;
	}

	uint32 CapW = 0, CapH = 0;
	PhotoCaptureCameraMath::ComputeCaptureResolution(CaptureWidth, Asset.Aspect, CapW, CapH);

	if (!PhotoAsset::ApplyStandaloneBakeOutputs(Asset, AssetPath))
	{
		OutStatus = "Bake failed - invalid output paths";
		return false;
	}

	FSceneView SceneView;
	if (!PhotoAsset::BuildPreviewSceneView(Asset, CapW, CapH, SceneView))
	{
		OutStatus = "Bake failed - invalid preview camera view";
		return false;
	}

	// OwnedMeshes must outlive PreviewScene so preview components release mesh refs before GPU buffers free.
	TArray<TUniquePtr<UStaticMesh>> OwnedMeshes;
	FScopedPreviewScene PreviewScene;
	if (!PreviewScene.Initialize(GEditor))
	{
		OutStatus = "Bake failed - could not initialize preview scene";
		return false;
	}
	UWorld* PreviewWorld = PreviewScene.Scene.GetWorld();
	if (!PreviewWorld)
	{
		OutStatus = "Bake failed - preview world unavailable";
		return false;
	}

	// 열린 에디터 월드의 환경 액터(광원/스카이/안개)를 격리 프리뷰 월드로 복사하고, 광원이 없으면 중립 스튜디오 조명으로 폴백한다.
	bool bCopiedAnyLight = false;
	if (SourceEditorWorld)
	{
		for (ULevel* Level : SourceEditorWorld->GetLevels())
		{
			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor || SourceEditorWorld->IsPendingDestroy(Actor))
					continue;
				const bool bIsEnvironment =
					Cast<ADirectionalLightActor>(Actor) != nullptr ||
					Cast<AAmbientLightActor>(Actor) != nullptr ||
					Cast<ASkySphereActor>(Actor) != nullptr ||
					Cast<AExponentialHeightFogActor>(Actor) != nullptr;
				if (!bIsEnvironment)
					continue;

				if (AActor* Copied = PreviewWorld->DuplicateActor(Actor))
				{
					Copied->SetActorEnableCollision(false);
					if (Cast<ADirectionalLightActor>(Copied) || Cast<AAmbientLightActor>(Copied))
						bCopiedAnyLight = true;
				}
			}
		}
	}
	if (!bCopiedAnyLight)
		PreviewScene.Scene.Setup();

	// .kphoto 조각들을 원점 기준 사진 로컬 공간에 스폰한다.
	TArray<UStaticMeshComponent*> ForegroundMeshes;
	for (const FPhotoPuzzlePiece& Piece : Asset.Pieces)
	{
		TUniquePtr<UStaticMesh> RuntimeMesh = BuildPreviewStaticMesh(
			Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot);
		if (!RuntimeMesh)
			continue;

		AActor* PieceActor = PreviewWorld->SpawnActor<AActor>();
		if (!PieceActor)
			continue;
		PieceActor->SetActorEnableCollision(false);

		USceneComponent* Root = PieceActor->GetRootComponent();
		if (!Root)
		{
			Root = Cast<USceneComponent>(PieceActor->AddComponent(USceneComponent::StaticClass(), "Root", false));
			if (Root)
			{
				PieceActor->SetRootComponent(Root);
				Root->RegisterComponent();
			}
		}
		if (!Root)
			continue;
		Root->SetTransform(Piece.BoxInPhoto);

		auto* MeshComp = Cast<UStaticMeshComponent>(
			PieceActor->AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
		if (!MeshComp)
			continue;
		MeshComp->SetupAttachment(Root);
		MeshComp->SetTransform(Piece.MeshInBox);
		MeshComp->SetCollisionProfileName(FName("NoCollision"));
		MeshComp->SetStaticMesh(RuntimeMesh.get());
		for (int32 Slot = 0; Slot < RuntimeMesh->Materials.Num(); ++Slot)
		{
			if (RuntimeMesh->Materials[Slot])
				MeshComp->SetMaterial(Slot, RuntimeMesh->Materials[Slot]);
		}
		MeshComp->RegisterComponent();

		ForegroundMeshes.Add(MeshComp);
		OwnedMeshes.Add(std::move(RuntimeMesh));
	}

	TArray<AActor*> CapturedActors;
	if (!PhotoCaptureShared::SpawnBakedActorsForPreview(*PreviewWorld, Asset, AssetPath, CapturedActors))
	{
		OutStatus = "Bake failed - could not preview captured actors";
		return false;
	}

	const FSceneRenderOptions Options = BuildCleanPreviewCaptureOptions(BaseRenderOptions);
	PreviewWorld->GetScene().UpdateAllTransforms();

	// 1패스: 썸네일 PNG 저장
	if (!RenderPreviewWorldToPng(PreviewWorld, Renderer, SceneView, CapW, CapH, Options,
		PhotoAsset::ResolveDiskPath(Asset.ThumbnailPath)))
	{
		OutStatus = "Bake failed - could not render or save thumbnail PNG";
		return false;
	}

	// 2패스: bIncludeBackdrop == true일 때 전경 조각을 숨기고 배경판 PNG 저장
	if (Asset.bIncludeBackdrop)
	{
		for (AActor* Actor : CapturedActors)
			for (UActorComponent* Component : Actor->GetComponents())
				if (auto* Primitive = Cast<UPrimitiveComponent>(Component))
				{
					Primitive->SetVisibility(false);
					Primitive->SetHiddenInGame(true);
				}
		for (UStaticMeshComponent* MeshComp : ForegroundMeshes)
		{
			if (!MeshComp)
				continue;
			MeshComp->SetVisibility(false);
			MeshComp->SetHiddenInGame(true);
		}
		PreviewWorld->GetScene().UpdateAllTransforms();

		if (!RenderPreviewWorldToPng(PreviewWorld, Renderer, SceneView, CapW, CapH, Options,
			PhotoAsset::ResolveDiskPath(Asset.BackdropTexturePath)))
		{
			OutStatus = "Bake failed - could not render or save backdrop PNG";
			return false;
		}
	}

	FString SaveError;
	if (!PhotoAsset::SaveToFile(Asset, AssetPath, &SaveError))
	{
		OutStatus = SaveError.empty() ? "Bake failed - could not update .kphoto" : ("Bake failed - " + SaveError);
		return false;
	}

	UAssetManager::Get().ReloadTexture(Asset.ThumbnailPath, false);
	if (Asset.bIncludeBackdrop && !Asset.BackdropTexturePath.empty())
		UAssetManager::Get().ReloadTexture(Asset.BackdropTexturePath, false);

	if (SourceEditorWorld)
	{
		for (ULevel* Level : SourceEditorWorld->GetLevels())
		{
			for (AActor* Actor : Level->GetActors())
			{
				if (auto* Pickup = Cast<APhotoPickupActor>(Actor); Pickup && !SourceEditorWorld->IsPendingDestroy(Pickup))
				{
					if (PhotoAsset::NormalizeAssetPath(Pickup->PhotoAssetPath) == AssetPath)
						Pickup->RefreshPhotoVisual();
				}
			}
		}
	}

	OutStatus = "Baked thumbnail (" + std::to_string(CapW) + "x" + std::to_string(CapH) + ") -> " + Asset.ThumbnailPath;
	return true;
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
				if (PickPhotoAssetFile(true, NormalizedAsset, Picked))
				{
					FScopedPropertyEdit Change;
					Camera->OutputAssetPath = Picked;
				}
			}
			ImGui::SameLine();
			ImGui::TextWrapped("%s", NormalizedAsset.empty() ? "(empty)" : NormalizedAsset.c_str());

			DrawPathRow("Derived Thumbnail", ThumbPath, "(none)");

			if (Camera->bIncludeBackdrop)
			{
				DrawPathRow("Derived Backdrop", BackdropPath, "(none)");

				const char* BackdropStyleName = "Default";
				switch (Camera->GetEffectiveBackdropFilterStyle())
				{
				case EMaterialRenderStyle::Grayscale: BackdropStyleName = "Grayscale"; break;
				case EMaterialRenderStyle::Painterly: BackdropStyleName = "Painterly"; break;
				case EMaterialRenderStyle::Sketch:    BackdropStyleName = "Sketch"; break;
				case EMaterialRenderStyle::PixelArt:  BackdropStyleName = "Pixel Art"; break;
				default: break;
				}
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				DetailsPrivate::DrawPropertyGridLabel("Effective Backdrop Style");
				ImGui::TableSetColumnIndex(1);
				ImGui::TextUnformatted(BackdropStyleName);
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

		DrawBakeStatusText(Camera->WasLastBakeSuccess(), Camera->GetLastBakeStatus());

		ImGui::Separator();
		DrawPngPreview("Baked Thumbnail", ThumbPath);
		if (Camera->bIncludeBackdrop)
		{
			ImGui::Spacing();
			DrawPngPreview("Baked Backdrop", BackdropPath);
		}
	}
};

class FPhotoPickupCustomization final : public IDetailCustomization
{
public:
	void CustomizeDetails(const TArray<UObject*>& Objects, ImFont*) override
	{
		if (Objects.Num() != 1)
			return;
		auto* Pickup = Cast<APhotoPickupActor>(Objects[0]);
		if (!Pickup)
			return;

		if (!ImGui::CollapsingHeader("Photo Pickup", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		const FString NormalizedAsset = PhotoAsset::NormalizeAssetPath(Pickup->PhotoAssetPath);
		const FString DerivedThumb = Pickup->GetResolvedThumbnailPath().empty()
			? PhotoAsset::DeriveThumbnailPath(NormalizedAsset)
			: Pickup->GetResolvedThumbnailPath();

		FPhotoAssetMetadata Metadata;
		std::error_code Ec;
		const fs::path AssetDiskPath = PhotoAsset::ResolveDiskPath(NormalizedAsset);
		const bool bAssetExists = !AssetDiskPath.empty() && fs::exists(AssetDiskPath, Ec);
		const bool bHasMetadata = bAssetExists && PhotoAsset::ReadMetadataFromFile(NormalizedAsset, Metadata);

		if (DetailsPrivate::BeginPropertyGridTable("PhotoPickupInfo"))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DetailsPrivate::DrawPropertyGridLabel("Photo Asset");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::Button("Browse..."))
			{
				FString Picked;
				if (PickPhotoAssetFile(false, NormalizedAsset, Picked))
				{
					FScopedPropertyEdit Change;
					Pickup->SetPhotoAssetPath(Picked);
					LastStatusOwner = nullptr;
				}
			}
			ImGui::SameLine();
			ImGui::TextWrapped("%s", NormalizedAsset.empty() ? "(none)" : NormalizedAsset.c_str());

			DrawPathRow("Derived Thumbnail", DerivedThumb, "(none)");

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DetailsPrivate::DrawPropertyGridLabel("Asset Info");
			ImGui::TableSetColumnIndex(1);
			if (bHasMetadata)
			{
				ImGui::Text("Aspect %.3f | Backdrop: %s",
					Metadata.Aspect, Metadata.bIncludeBackdrop ? "On" : "Off");
			}
			else if (!NormalizedAsset.empty())
			{
				ImGui::TextColored(EditorColor::ToVec4(EditorColor::Warning),
					bAssetExists ? "Invalid .kphoto format" : ".kphoto file not found");
			}
			else
			{
				ImGui::TextDisabled("Select a .kphoto asset");
			}

			DetailsPrivate::EndPropertyGridTable();
		}

		FLevelEditorViewportClient* ActiveClient = GCurrentLevelEditingViewportClient;
		const bool bIsPlaying = GEditor && GEditor->IsPlaying();
		const bool bCanBake = bAssetExists && !bIsPlaying;

		ImGui::BeginDisabled(!bCanBake);
		if (ImGui::Button("Bake Thumbnail from Photo Data"))
		{
			const FSceneRenderOptions* BaseOptions = ActiveClient ? &ActiveClient->GetEngineShowFlags() : nullptr;
			bLastBakeSuccess = BakeThumbnailFromPhotoAsset(
				NormalizedAsset, Pickup->GetWorld(), BaseOptions, LastBakeStatus);
			LastStatusOwner = Pickup;
			Pickup->RefreshPhotoVisual();
			if (bLastBakeSuccess)
				KRS_LOG(Info, "[PhotoPickup] {}", LastBakeStatus);
			else
				KRS_LOG(Warning, "[PhotoPickup] {}", LastBakeStatus);
		}
		ImGui::EndDisabled();

		if (LastStatusOwner.Get() == Pickup)
			DrawBakeStatusText(bLastBakeSuccess, LastBakeStatus);

		ImGui::Separator();
		const FString ThumbToDraw = bHasMetadata && !Metadata.ThumbnailPath.empty()
			? Metadata.ThumbnailPath
			: DerivedThumb;
		DrawPngPreview("Thumbnail Preview", ThumbToDraw);
		if (bHasMetadata && Metadata.bIncludeBackdrop && !Metadata.BackdropTexturePath.empty())
		{
			ImGui::Spacing();
			DrawPngPreview("Backdrop Preview", Metadata.BackdropTexturePath);
		}
	}

private:
	TWeakObjectPtr<APhotoPickupActor> LastStatusOwner;
	FString LastBakeStatus;
	bool bLastBakeSuccess = false;
};
}

namespace DetailsPrivate
{
	void RegisterPhotoPuzzleDetailCustomizations()
	{
		FDetailCustomizationRegistry::RegisterCustomClassLayout(
			APhotoCaptureCameraActor::StaticClass(),
			std::make_unique<FPhotoCaptureCameraCustomization>());
		FDetailCustomizationRegistry::RegisterCustomClassLayout(
			APhotoPickupActor::StaticClass(),
			std::make_unique<FPhotoPickupCustomization>());
	}
}
