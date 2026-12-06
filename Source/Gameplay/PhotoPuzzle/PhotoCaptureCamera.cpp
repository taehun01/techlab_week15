#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCamera.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Gameplay/PhotoPuzzle/PhotoBackdropCapture.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCameraMath.h"
#include "Gameplay/PhotoPuzzle/PhotoCuttableComponent.h"
#include "Gameplay/PhotoPuzzle/PhotoInteraction.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"

#include "Asset/AssetManager.h"
#include "Components/BoxComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "Launch/LaunchEngineLoop.h"
#include "Render/LineBatcher.h"
#include "Render/RenderDevice.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderData.h"
#include "Render/SceneRenderOptions.h"
#include "Render/SceneRenderer.h"
#include "Render/SceneView.h"
#include "Render/SceneViewTargets.h"
#include "UObject/WeakObjectPtr.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace
{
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

struct FScopedHideActors
{
	struct FBackup
	{
		TWeakObjectPtr<UPrimitiveComponent> Primitive;
		bool bVisible = true;
		bool bHiddenInGame = false;
	};

	FScopedHideActors(UWorld* InWorld, const TArray<AActor*>& Actors)
		: World(InWorld)
	{
		for (AActor* Actor : Actors)
		{
			if (!Actor || (World && World->IsPendingDestroy(Actor)))
				continue;
			for (UActorComponent* Comp : Actor->GetComponents())
			{
				auto* Primitive = Cast<UPrimitiveComponent>(Comp);
				if (!Primitive)
					continue;
				Backups.Add({Primitive, Primitive->IsVisible(), Primitive->IsHiddenInGame()});
				Primitive->SetVisibility(false);
				Primitive->SetHiddenInGame(true);
			}
		}
		if (World)
			World->GetScene().UpdateAllTransforms();
	}

	~FScopedHideActors()
	{
		for (const FBackup& Entry : Backups)
		{
			if (UPrimitiveComponent* Primitive = Entry.Primitive.Get())
			{
				Primitive->SetVisibility(Entry.bVisible);
				Primitive->SetHiddenInGame(Entry.bHiddenInGame);
			}
		}
		if (World)
			World->GetScene().UpdateAllTransforms();
	}

	UWorld* World = nullptr;
	TArray<FBackup> Backups;
};

struct FScopedTempBackdrop
{
	// 1패스 썸네일 캡처 동안 스타일화된 배경판을 임시 배치하고 종료 시 제거한다.
	FScopedTempBackdrop(UWorld* InWorld, const FTransform& Anchor, const FStaticMeshData& MeshData, UTexture2D* Texture)
		: World(InWorld)
	{
		if (!World || !Texture || MeshData.Vertices.IsEmpty())
			return;
		auto* Spawned = World->SpawnActor<APhotoPuzzleBackdrop>();
		if (!Spawned)
			return;
		if (USceneComponent* Root = Spawned->GetRootComponent())
			Root->SetTransform(Anchor);
		TSharedPtr<UTexture2D> NonOwning(Texture, [](UTexture2D*) {});
		if (!Spawned->InitializeBackdrop(MeshData, std::move(NonOwning)))
		{
			World->DestroyActor(Spawned);
			return;
		}
		Backdrop = Spawned;
		World->GetScene().UpdateAllTransforms();
	}

	// 임시 배치한 배경판 액터를 월드에서 제거하고 씬 변환을 정리한다.
	~FScopedTempBackdrop()
	{
		if (World && Backdrop.IsValid() && !World->IsPendingDestroy(Backdrop.Get()))
		{
			World->DestroyActor(Backdrop.Get());
			World->GetScene().UpdateAllTransforms();
		}
	}

	UWorld* World = nullptr;
	TWeakObjectPtr<APhotoPuzzleBackdrop> Backdrop;
};

FSceneRenderOptions BuildCleanCaptureOptions(UWorld* World, const FSceneRenderOptions* BaseRenderOptions)
{
	FSceneRenderOptions Options{};
	if (BaseRenderOptions)
	{
		Options = *BaseRenderOptions;
	}
	else if (GEngine)
	{
		if (FWorldContext* Context = GEngine->GetWorldContextFromWorld(World); Context && Context->GameViewport)
			Options = Context->GameViewport->EngineShowFlags;
		else
			Options.LightingModel = ELightingModel::Phong;
	}

	// 캡처 시에는 중립 노출(1.0)과 표준 2.2 감마로 찍고, 후처리/디버그 오버레이 및 그림자 캐시를 끈다.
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

bool RenderViewToPng(
	UWorld* World,
	FRenderer* Renderer,
	const FMinimalViewInfo& POV,
	uint32 Width,
	uint32 Height,
	const FSceneRenderOptions& Options,
	const std::filesystem::path& DiskPath,
	EMaterialRenderStyle FilterStyle)
{
	if (!World || !Renderer || Width == 0 || Height == 0 || DiskPath.empty())
		return false;

	FSceneView SceneView;
	SceneView.ViewIndex = 0;
	SceneView.bGameView = true;
	SceneView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(Width), static_cast<float>(Height)};
	SceneView.PhotoFilterStyle = FilterStyle;
	SceneView.PhotoFilterRect = SceneView.ViewRect;
	SceneView.ViewLocation = POV.Location;
	SceneView.ViewRotation = POV.Rotation;
	SceneView.ViewForward = POV.Rotation.Quaternion().GetForwardVector().GetSafeNormal();
	SceneView.ViewMatrix = POV.CalculateViewMatrix();
	SceneView.ProjectionMatrix = POV.CalculateProjectionMatrix();
	SceneView.ViewProjectionMatrix = SceneView.ViewMatrix * SceneView.ProjectionMatrix;
	SceneView.FieldOfView = POV.FOV;
	SceneView.AspectRatio = POV.AspectRatio;
	SceneView.NearClip = POV.NearClip;
	SceneView.FarClip = POV.FarClip;
	SceneView.bIsPerspective = true;
	SceneView.bIsWireframe = false;
	SceneView.Frustum = ExtractFrustumPlanes(SceneView.ViewProjectionMatrix);
	SceneView.FrustumCorners = GenerateFrustumCorners(SceneView.ViewProjectionMatrix.Inverse());

	ID3D11DeviceContext* Context = FRenderDevice::Get() ? FRenderDevice::Get()->GetContext() : nullptr;
	FScopedRenderTargetBackup TargetBackup(Context);

	FSceneViewTargets TempTargets;
	FSceneRenderData TempRenderData;
	if (!TempTargets.Resize(Width, Height))
		return false;

	FSceneRenderer SceneRenderer(World, SceneView, TempRenderData);
	SceneRenderer.InitViews(Renderer, Options);
	if (!SceneRenderer.Render(Renderer, TempTargets, Options))
		return false;

	FTexture2D* RenderedColor = TempTargets.GetFrontSceneColor();
	return RenderedColor && FPhotoCapture::SaveTextureToPng(RenderedColor, DiskPath);
}
}

APhotoCaptureCameraActor::APhotoCaptureCameraActor()
{
	SetActorEnableCollision(false);

	CameraRoot = CreateDefaultSubobject<USceneComponent>("CameraRoot");
	SetRootComponent(CameraRoot);

	CameraMeshComponent = CreateDefaultSubobject<UStaticMeshComponent>("CameraMeshComponent");
	CameraMeshComponent->SetupAttachment(CameraRoot);
	CameraMeshComponent->SetEditorIcon(true);
	CameraMeshComponent->SetHiddenInGame(true);
	CameraMeshComponent->SetHiddenInDetails(true);
	CameraMeshComponent->SetCollisionProfileName(FName("NoCollision"));
	CameraMeshComponent->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Engine/Models/Camera/MatineeCam_SM.obj"));
	CameraMeshComponent->SetCastShadow(false);
	CameraMeshComponent->SetReceiveShadow(false);
	CameraMeshComponent->bReceivesDecals = false;
	CameraMeshComponent->bGenerateOverlapEvents = false;
}

void APhotoCaptureCameraActor::BeginPlay()
{
	Super::BeginPlay();
	SetActorEnableCollision(false);
	if (CameraRoot)
		CameraRoot->SetHiddenInGame(true, true);
}

void APhotoCaptureCameraActor::DrawEditorDebug(FLineBatcher* LineBatcher, bool bSelected) const
{
	if (!LineBatcher || !CameraRoot || HasBegunPlay() || (!bSelected && !bDrawFrustumAlways))
		return;

	const float ExactAspect = GetCaptureAspectForResolution();
	const float SafeNear = std::max(NearClip, 1.0f);
	const float SafeFar = std::max(CaptureMaxDepth, SafeNear + 1.0f);
	const float VFov = GetCroppedVerticalFovDeg();

	const FVector Location = CameraRoot->GetWorldLocation();
	const FRotator Rotation = CameraRoot->GetWorldRotation();

	FVector Corners[8];
	PhotoCaptureCameraMath::ComputeFrustumCornersWorld(
		Location, Rotation, ExactAspect, SafeNear, SafeFar, VFov, Corners);

	const FVector4 FrustumColor = bSelected
		? FVector4(0.25f, 0.95f, 1.0f, 1.0f)
		: FVector4(0.15f, 0.55f, 0.72f, 0.85f);
	const FVector4 GuideColor = bSelected
		? FVector4(0.95f, 0.85f, 0.35f, 0.95f)
		: FVector4(0.55f, 0.50f, 0.25f, 0.75f);

	// Near & Far rectangles (0:TL, 1:TR, 2:BR, 3:BL)
	for (int32 i = 0; i < 4; ++i)
	{
		const int32 Next = (i + 1) % 4;
		LineBatcher->AddLine(Corners[i], Corners[Next], FrustumColor);
		LineBatcher->AddLine(Corners[4 + i], Corners[4 + Next], FrustumColor);
		LineBatcher->AddLine(Corners[i], Corners[4 + i], FrustumColor);
		LineBatcher->AddLine(Location, Corners[i], GuideColor);
	}

	// Up-orientation marker above near top edge
	const FVector NearTopMid = (Corners[0] + Corners[1]) * 0.5f;
	const FVector Up = Rotation.Quaternion().GetUpVector().GetSafeNormal();
	const float NearHalfH = (Corners[0] - Corners[3]).Size() * 0.5f;
	const float MarkerHeight = std::max(NearHalfH * 0.28f, 2.0f);
	const FVector MarkerLeft = NearTopMid + (Corners[0] - NearTopMid) * 0.22f;
	const FVector MarkerRight = NearTopMid + (Corners[1] - NearTopMid) * 0.22f;
	const FVector MarkerTip = NearTopMid + Up * MarkerHeight;
	LineBatcher->AddLine(MarkerLeft, MarkerTip, GuideColor);
	LineBatcher->AddLine(MarkerRight, MarkerTip, GuideColor);
}

float APhotoCaptureCameraActor::GetEffectiveAspect() const
{
	return PhotoCaptureCameraMath::ResolveAspectRatio(static_cast<int32>(AspectPreset), CustomAspect);
}

float APhotoCaptureCameraActor::GetCroppedVerticalFovDeg() const
{
	return PhotoCaptureCameraMath::ComputeCroppedVerticalFovDeg(
		std::clamp(CaptureFOV, 20.0f, 120.0f),
		PhotoCaptureCameraMath::DefaultFrameHeightOnScreen);
}

float APhotoCaptureCameraActor::GetCaptureAspectForResolution() const
{
	uint32 CapW = 0, CapH = 0;
	GetCaptureResolution(CapW, CapH);
	return CapH > 0 ? static_cast<float>(CapW) / static_cast<float>(CapH) : GetEffectiveAspect();
}

void APhotoCaptureCameraActor::GetCaptureResolution(uint32& OutWidth, uint32& OutHeight) const
{
	PhotoCaptureCameraMath::ComputeCaptureResolution(CaptureWidth, GetEffectiveAspect(), OutWidth, OutHeight);
}

FString APhotoCaptureCameraActor::GetNormalizedOutputAssetPath() const
{
	return PhotoCaptureCameraMath::EnsurePhotoAssetExtension(OutputAssetPath);
}

FString APhotoCaptureCameraActor::GetDerivedThumbnailPath() const
{
	const FString AssetPath = GetNormalizedOutputAssetPath();
	return AssetPath.empty() ? FString{} : PhotoAsset::DeriveThumbnailPath(AssetPath);
}

FString APhotoCaptureCameraActor::GetDerivedBackdropTexturePath() const
{
	const FString AssetPath = GetNormalizedOutputAssetPath();
	return (bIncludeBackdrop && !AssetPath.empty()) ? PhotoAsset::DeriveBackdropTexturePath(AssetPath) : FString{};
}

// 배경판 캡처에 실제로 적용할 렌더 스타일을 반환한다.
EMaterialRenderStyle APhotoCaptureCameraActor::GetEffectiveBackdropFilterStyle() const
{
	if (bCaptureGrayscale)
		return EMaterialRenderStyle::Grayscale;
	switch (BackdropFilterStyle)
	{
	case EPhotoBackdropStyle::Grayscale: return EMaterialRenderStyle::Grayscale;
	case EPhotoBackdropStyle::Painterly: return EMaterialRenderStyle::Painterly;
	case EPhotoBackdropStyle::Sketch:    return EMaterialRenderStyle::Sketch;
	case EPhotoBackdropStyle::PixelArt:  return EMaterialRenderStyle::PixelArt;
	default:                             return EMaterialRenderStyle::Default;
	}
}

FMinimalViewInfo APhotoCaptureCameraActor::BuildCaptureView(float FarClip) const
{
	const float ExactAspect = GetCaptureAspectForResolution();
	const FVector Location = CameraRoot ? CameraRoot->GetWorldLocation() : GetActorLocation();
	const FRotator Rotation = CameraRoot ? CameraRoot->GetWorldRotation() : GetActorRotation();
	const float SafeNear = std::max(NearClip, 1.0f);
	const float SafeFar = std::max(FarClip, std::max(CaptureMaxDepth, SafeNear + 1.0f));
	return PhotoCaptureCameraMath::BuildCaptureView(
		Location, Rotation, ExactAspect, SafeNear, SafeFar, GetCroppedVerticalFovDeg());
}

void APhotoCaptureCameraActor::SnapToView(const FVector& Location, const FRotator& Rotation)
{
	if (CameraRoot)
		CameraRoot->SetWorldLocationAndRotation(Location, Rotation, false);
}

bool APhotoCaptureCameraActor::BakePhoto(FString* OutError, const FSceneRenderOptions* BaseRenderOptions)
{
	auto Fail = [&](const FString& Message) -> bool
	{
		bLastBakeSuccess = false;
		LastBakeStatus = Message;
		if (OutError)
			*OutError = Message;
		return false;
	};

	UWorld* CurrentWorld = GetWorld();
	if (!CameraRoot || !CurrentWorld || !GEngine)
		return Fail("Bake failed - camera has no active world");

	FRenderer* Renderer = GEngine->GetEngineLoop().GetRenderer();
	if (!Renderer)
		return Fail("Bake failed - renderer unavailable");

	const FString AssetPath = GetNormalizedOutputAssetPath();
	if (AssetPath.empty())
		return Fail("Bake failed - OutputAssetPath is empty");

	const FString ThumbnailPath = PhotoAsset::DeriveThumbnailPath(AssetPath);
	const FString BackdropTexturePath = bIncludeBackdrop ? PhotoAsset::DeriveBackdropTexturePath(AssetPath) : FString{};
	const std::filesystem::path ThumbnailDiskPath = PhotoAsset::ResolveDiskPath(ThumbnailPath);
	const std::filesystem::path BackdropDiskPath = bIncludeBackdrop
		? PhotoAsset::ResolveDiskPath(BackdropTexturePath)
		: std::filesystem::path{};

	uint32 CapW = 0, CapH = 0;
	GetCaptureResolution(CapW, CapH);
	const float SafeNear = std::max(NearClip, 1.0f);
	const float FarClip = std::max(100000.0f, CaptureMaxDepth * 2.0f);
	const float FarDepth = std::min(std::max(CaptureMaxDepth, SafeNear + 1.0f), FarClip);

	const FMinimalViewInfo POV = BuildCaptureView(FarClip);
	const FTransform Anchor(POV.Rotation.Quaternion(), POV.Location);
	const FMatrix AnchorMatrix = Anchor.GetLocalMatrix();
	const FMatrix WorldToAnchor = AnchorMatrix.Inverse();
	const FMatrix ViewProj = POV.CalculateViewMatrix() * POV.CalculateProjectionMatrix();
	const FFrustumPlanes WorldVolume = PhotoCaptureCameraMath::BuildWorldCaptureVolume(POV, FarDepth);

	const EMaterialRenderStyle FilterStyle = bCaptureGrayscale ? EMaterialRenderStyle::Grayscale : EMaterialRenderStyle::Default;

	// 1. 비파괴 조각 추출: 원본 씬의 어떤 액터도 수정하지 않고 교집합 조각만 추출한다.
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<AActor*> ForegroundActors;
	for (ULevel* Level : CurrentWorld->GetLevels())
	{
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || CurrentWorld->IsPendingDestroy(Actor))
				continue;
			const UPhotoCuttableComponent* Cuttable = PhotoCuttable::Find(Actor);
			if (!Cuttable || !Cuttable->CanBeCapturedAsPiece() || Cuttable->IsCompletelyRemoved())
				continue;

			const UStaticMeshComponent* Mesh = Cuttable->GetMesh();
			UStaticMesh* Source = Mesh ? Mesh->GetStaticMesh() : nullptr;
			if (!Source)
				continue;

			PhotoCaptureCameraMath::FPhotoCaptureCandidate Candidate;
			Candidate.SourceMesh = &Source->GetMeshData();
			Candidate.ExistingSolid = Cuttable->GetPhotoCutSolid();
			if (!Candidate.ExistingSolid)
				Candidate.InitialSolidResult = &Source->GetOrCreateInitialCutSolid();
			const FBox LocalBounds = Mesh->CalcLocalBounds();
			Candidate.LocalBounds = LocalBounds;
			Candidate.MeshToWorld = Mesh->GetWorldMatrix();
			Candidate.BoxToWorld = FTransform(Mesh->GetWorldRotation(), Mesh->GetWorldLocation(), Mesh->GetWorldScale3D());
			Candidate.MeshInBox = FTransform::Identity;
			Candidate.BoxExtent = (LocalBounds.Max.X >= LocalBounds.Min.X &&
				LocalBounds.Max.Y >= LocalBounds.Min.Y &&
				LocalBounds.Max.Z >= LocalBounds.Min.Z)
				? (LocalBounds.Max - LocalBounds.Min) * 0.5f
				: FVector(50.0f, 50.0f, 50.0f);

			Candidate.Mobility = Mesh->GetMobility();
			const FBodyInstance& Body = Mesh->GetBodyInstance();
			Candidate.Body = &Body;
			Candidate.bBodyValid = Body.IsValidBodyInstance();
			Candidate.bSimulatePhysics = Body.GetBodyType() == EPhysicsBodyType::Simulated;
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
				Candidate.Materials.Add(PhotoCaptureShared::ApplyFilterStyleToMaterial(Mesh->GetMaterial(Slot), FilterStyle));

			Candidate.bPhotoCaptureTarget = Cuttable->bCanBeCaptured;
			Candidate.bEnforceCaptureTargetFlag = false;
			Candidate.bCanCapture = true;
			Candidate.bShownInGame = Mesh->IsShown(true);
			Candidate.bHasDebugCut = Cuttable->HasDebugPhotoCut();

			FPhotoPuzzlePiece Piece;
			FString ExtractError;
			const auto Status = PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				Candidate, Anchor, WorldToAnchor, WorldVolume, Piece, &ExtractError);
			if (Status == PhotoCaptureCameraMath::EPhotoExtractStatus::Failed)
				return Fail(ExtractError.empty() ? "Bake failed - unsupported target geometry" : ExtractError);
			if (Status == PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted)
			{
				Pieces.Add(std::move(Piece));
				ForegroundActors.Add(Actor);
			}
		}
	}

	// 1-2. 비파괴 비-절삭 액터 수집 (StaticMesh, Battery, PhotoPickup, PowerPad, TV, Portal)
	TArray<FPhotoCapturedActor> CapturedActors;
	TArray<TWeakObjectPtr<AActor>> CapturedSourceActors;
	for (AActor* Actor : ForegroundActors)
		CapturedSourceActors.Add(Actor);
	const int32 PieceSourceCount = CapturedSourceActors.Num();
	PhotoCaptureShared::CollectCapturedActorsInVolume(
		*CurrentWorld, WorldVolume, Anchor, FilterStyle, CapturedActors, &CapturedSourceActors, true);
	for (int32 Index = PieceSourceCount; Index < CapturedSourceActors.Num(); ++Index)
	{
		if (AActor* Raw = CapturedSourceActors[Index].Get())
			ForegroundActors.Add(Raw);
	}

	// 2. 오프스크린 렌더링 (1패스: 썸네일 PNG, 2패스: bIncludeBackdrop 시 전경 숨김 배경판 PNG)
	const FSceneRenderOptions Options = BuildCleanCaptureOptions(CurrentWorld, BaseRenderOptions);
	const EMaterialRenderStyle BackdropStyle = GetEffectiveBackdropFilterStyle();
	const FMatrix PhotoToClip = AnchorMatrix * ViewProj;
	FStaticMeshData BackdropMeshData;
	if (bIncludeBackdrop)
	{
		const FVector LocalForward = WorldToAnchor.TransformVector(POV.Rotation.Quaternion().GetForwardVector()).GetSafeNormal();
		const float BackdropDepth = std::min(std::max(FarDepth * 4.5f, 8000.0f), FarClip * 0.5f);
		BackdropMeshData = PhotoAsset::BuildBackdropMeshData(PhotoToClip, LocalForward, BackdropDepth);
	}
	CurrentWorld->GetScene().UpdateAllTransforms();

	const bool bUseStyledBackdropInThumb =
		bIncludeBackdrop && FilterStyle == EMaterialRenderStyle::Default && BackdropStyle != EMaterialRenderStyle::Default;
	if (bUseStyledBackdropInThumb)
	{
		bool bBackdropRendered = false;
		{
			FScopedHideActors HideForeground(CurrentWorld, ForegroundActors);
			bBackdropRendered = RenderViewToPng(CurrentWorld, Renderer, POV, CapW, CapH, Options, BackdropDiskPath, BackdropStyle);
		}
		if (!bBackdropRendered)
			return Fail("Bake failed - could not render or save backdrop PNG");

		UTexture2D* StyledBgTex = UAssetManager::Get().ReloadTexture(BackdropTexturePath, false);
		if (!StyledBgTex)
			StyledBgTex = UAssetManager::Get().LoadTexture(BackdropTexturePath, false);
		FScopedTempBackdrop TempBackdrop(CurrentWorld, Anchor, BackdropMeshData, StyledBgTex);
		if (!RenderViewToPng(CurrentWorld, Renderer, POV, CapW, CapH, Options, ThumbnailDiskPath, FilterStyle))
			return Fail("Bake failed - could not render or save thumbnail PNG");
	}
	else
	{
		if (!RenderViewToPng(CurrentWorld, Renderer, POV, CapW, CapH, Options, ThumbnailDiskPath, FilterStyle))
			return Fail("Bake failed - could not render or save thumbnail PNG");

		if (bIncludeBackdrop)
		{
			bool bBackdropRendered = false;
			{
				FScopedHideActors HideForeground(CurrentWorld, ForegroundActors);
				bBackdropRendered = RenderViewToPng(CurrentWorld, Renderer, POV, CapW, CapH, Options, BackdropDiskPath, BackdropStyle);
			}
			if (!bBackdropRendered)
				return Fail("Bake failed - could not render or save backdrop PNG");
		}
	}

	// 3. .kphoto JSON 저장
	FPhotoAssetData Asset;
	Asset.Version = FPhotoAssetData::CurrentVersion;
	Asset.Aspect = POV.AspectRatio;
	Asset.NearClip = SafeNear;
	Asset.CaptureMaxDepth = FarDepth;
	Asset.bIncludeBackdrop = bIncludeBackdrop;
	Asset.ThumbnailPath = ThumbnailPath;
	Asset.BackdropTexturePath = BackdropTexturePath;
	Asset.PhotoToClip = PhotoToClip;
	Asset.VolumeInPhoto = PhotoAsset::ToLocalVolume(WorldVolume, AnchorMatrix);
	if (bIncludeBackdrop)
		Asset.BackdropMesh = std::move(BackdropMeshData);
	Asset.FrozenLight = PhotoLightingCapture::Capture(*CurrentWorld, AnchorMatrix, WorldVolume, true);
	Asset.Pieces = std::move(Pieces);
	Asset.CapturedActors = std::move(CapturedActors);
	if (bRequireUprightPlacement)
		Asset.RequiredPlacementRoll = -POV.Rotation.Roll;

	FString SaveError;
	if (!PhotoAsset::SaveToFile(Asset, AssetPath, &SaveError))
		return Fail(SaveError.empty() ? "Bake failed - could not save .kphoto" : SaveError);

	// 4. 텍스처 캐시 핫리로드 및 동일 에셋을 가리키는 씬 내 사진 픽업 시각 갱신
	UAssetManager::Get().ReloadTexture(ThumbnailPath, false);
	if (bIncludeBackdrop && !BackdropTexturePath.empty())
		UAssetManager::Get().ReloadTexture(BackdropTexturePath, false);

	for (ULevel* Level : CurrentWorld->GetLevels())
	{
		for (AActor* Actor : Level->GetActors())
		{
			if (auto* Pickup = Cast<APhotoPickupActor>(Actor); Pickup && !CurrentWorld->IsPendingDestroy(Pickup))
			{
				if (PhotoAsset::NormalizeAssetPath(Pickup->PhotoAssetPath) == AssetPath)
					Pickup->RefreshPhotoVisual();
			}
		}
	}

	bLastBakeSuccess = true;
	LastBakeStatus = "Baked " + std::to_string(Asset.Pieces.Num()) + " piece(s), " +
		std::to_string(Asset.CapturedActors.Num()) + " actor(s) -> " + AssetPath;
	return true;
}
