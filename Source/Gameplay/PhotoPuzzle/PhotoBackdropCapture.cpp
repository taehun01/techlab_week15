#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoBackdropCapture.h"

#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Actor/PortalActor.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"
#include "Launch/LaunchEngineLoop.h"
#include "Math/Frustum.h"
#include "Render/RenderDevice.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderData.h"
#include "Render/SceneRenderOptions.h"
#include "Render/SceneRenderer.h"
#include "Render/SceneView.h"
#include "Render/SceneViewTargets.h"
#include "Render/Texture2D.h"

#include <d3d11.h>
#include <unordered_set>

namespace PhotoBackdropCapture
{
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

FSceneRenderOptions BuildCleanBackdropOptions(UWorld& World, const FSceneRenderOptions* BaseRenderOptions)
{
	FSceneRenderOptions Options{};
	if (BaseRenderOptions)
	{
		Options = *BaseRenderOptions;
	}
	else if (GEngine)
	{
		if (FWorldContext* Context = GEngine->GetWorldContextFromWorld(&World); Context && Context->GameViewport)
			Options = Context->GameViewport->EngineShowFlags;
		else
			Options.LightingModel = ELightingModel::Phong;
	}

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
bool IsPointInsideVolume(const FFrustumPlanes& Volume, const FVector& Point, float Tolerance)
{
	for (int32 i = 0; i < 6; ++i)
	{
		if (FVector::Dot(Volume.Planes[i].Normal, Point) + Volume.Planes[i].Distance < -Tolerance)
			return false;
	}
	return true;
}

bool HasAnyShownPrimitive(const AActor& Actor)
{
	for (UActorComponent* Comp : Actor.GetComponents())
	{
		const auto* Primitive = Cast<UPrimitiveComponent>(Comp);
		if (Primitive && Primitive->IsShown(true))
			return true;
	}
	return false;
}

bool DoesActorMeshIntersectVolume(const AActor& Actor, const FFrustumPlanes& Volume)
{
	for (UActorComponent* Comp : Actor.GetComponents())
	{
		const auto* Mesh = Cast<UStaticMeshComponent>(Comp);
		if (!Mesh || Mesh->IsEditorIcon() || !Mesh->GetStaticMesh() || !Mesh->IsShown(true))
			continue;
		uint32 PlaneMask = FrustumAllPlanesMask;
		if (ClassifyBoxInFrustum(Mesh->CalcLocalBounds().GetWorldAABB(Mesh->GetWorldMatrix()), Volume, PlaneMask) != EFrustumTest::Outside)
			return true;
	}
	return false;
}
} // namespace

FPortalBackdropClassification ClassifyPortalForCapture(const APortalActor& Portal, const FFrustumPlanes& Volume)
{
	const UWorld* World = Portal.GetWorld();
	if (!Portal.GetRootComponent() || (World && World->IsPendingDestroy(&Portal)) || !PhotoProtection::CanCapture(&Portal))
		return {};

	const bool bPointInside = IsPointInsideVolume(Volume, Portal.GetActorLocation(), 40.0f);
	const bool bMeshIntersects = DoesActorMeshIntersectVolume(Portal, Volume);
	const bool bHideInBackdrop = (bPointInside || bMeshIntersects) && HasAnyShownPrimitive(Portal);
	const bool bCloneActor = Portal.bPhotoCaptureTarget && bPointInside;
	return {bHideInBackdrop, bCloneActor};
}

void CollectPortalForegroundActors(
	const UWorld& World,
	const FFrustumPlanes& Volume,
	TArray<TWeakObjectPtr<AActor>>& OutForegroundActors)
{
	for (ULevel* Level : World.GetLevels())
	{
		if (!Level)
			continue;
		for (AActor* Actor : Level->GetActors())
		{
			if (auto* Portal = Cast<APortalActor>(Actor))
			{
				if (ClassifyPortalForCapture(*Portal, Volume).bHideInBackdrop)
					OutForegroundActors.Add(Actor);
			}
		}
	}
}

TArray<AActor*> CollectForegroundActors(const UWorld* World, const TArray<TWeakObjectPtr<AActor>>& RawActors)
{
	TArray<AActor*> Result;
	std::unordered_set<const AActor*> Seen;
	Seen.reserve(static_cast<size_t>(RawActors.Num()));

	for (const TWeakObjectPtr<AActor>& ActorPtr : RawActors)
	{
		AActor* Actor = ActorPtr.Get();
		if (!Actor || (World && World->IsPendingDestroy(Actor)))
			continue;
		if (Seen.insert(Actor).second)
			Result.Add(Actor);
	}
	return Result;
}

FScopedHideForegroundActors::FScopedHideForegroundActors(UWorld* InWorld, const TArray<AActor*>& InActors)
	: World(InWorld)
{
	std::unordered_set<const UPrimitiveComponent*> SeenPrimitives;

	for (AActor* Actor : InActors)
	{
		if (!Actor || (World && World->IsPendingDestroy(Actor)))
			continue;
		for (UActorComponent* Comp : Actor->GetComponents())
		{
			auto* Primitive = Cast<UPrimitiveComponent>(Comp);
			if (!Primitive || !SeenPrimitives.insert(Primitive).second)
				continue;

			Backups.Add({Primitive, Primitive->IsVisible(), Primitive->IsHiddenInGame()});
			Primitive->SetVisibility(false);
			Primitive->SetHiddenInGame(true);
		}
	}

	if (World && !Backups.IsEmpty())
		World->GetScene().UpdateAllTransforms();
}

FScopedHideForegroundActors::~FScopedHideForegroundActors()
{
	bool bRestoredAny = false;
	for (const FComponentBackup& Entry : Backups)
	{
		if (UPrimitiveComponent* Primitive = Entry.Primitive.Get())
		{
			Primitive->SetVisibility(Entry.bVisible);
			Primitive->SetHiddenInGame(Entry.bHiddenInGame);
			bRestoredAny = true;
		}
	}

	if (World && bRestoredAny)
		World->GetScene().UpdateAllTransforms();
}

TSharedPtr<UTexture2D> ResolveBackdropWithHiddenForeground(
	UWorld* World,
	const TArray<TWeakObjectPtr<AActor>>& RawForegroundActors,
	const TSharedPtr<UTexture2D>& PrimaryTexture,
	const std::function<TSharedPtr<UTexture2D>()>& OffscreenRenderPass)
{
	const TArray<AActor*> ForegroundActors = CollectForegroundActors(World, RawForegroundActors);
	if (ForegroundActors.IsEmpty())
		return PrimaryTexture;

	TSharedPtr<UTexture2D> RenderedBackdrop;
	{
		FScopedHideForegroundActors HideForeground(World, ForegroundActors);
		if (OffscreenRenderPass)
			RenderedBackdrop = OffscreenRenderPass();
	}

	return RenderedBackdrop ? RenderedBackdrop : PrimaryTexture;
}

TSharedPtr<UTexture2D> CaptureOffscreenBackdrop(
	UWorld& World,
	const FSceneView& CaptureView,
	const FPhotoFrame& CropFrame,
	const TArray<TWeakObjectPtr<AActor>>& RawForegroundActors,
	const TSharedPtr<UTexture2D>& PrimaryTexture,
	const FSceneRenderOptions* BaseRenderOptions,
	bool bGrayscale)
{
	return ResolveBackdropWithHiddenForeground(&World, RawForegroundActors, PrimaryTexture,
		[&]() -> TSharedPtr<UTexture2D>
		{
			if (!GEngine)
				return nullptr;
			FRenderer* Renderer = GEngine->GetEngineLoop().GetRenderer();
			if (!Renderer)
				return nullptr;

			if (CaptureView.ViewRect.Width <= 0.0f || CaptureView.ViewRect.Height <= 0.0f)
				return nullptr;
			const uint32 RenderW = static_cast<uint32>(CaptureView.ViewRect.Width);
			const uint32 RenderH = static_cast<uint32>(CaptureView.ViewRect.Height);
			if (RenderW == 0 || RenderH == 0 || CropFrame.Width == 0 || CropFrame.Height == 0 ||
				CropFrame.X > RenderW || CropFrame.Y > RenderH ||
				CropFrame.Width > RenderW - CropFrame.X || CropFrame.Height > RenderH - CropFrame.Y)
			{
				return nullptr;
			}

			FSceneView OffscreenView = CaptureView;
			OffscreenView.ViewIndex = 0;
			OffscreenView.bGameView = true;
			OffscreenView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(RenderW), static_cast<float>(RenderH)};
			OffscreenView.OverlayColor = FLinearColor{0.0f, 0.0f, 0.0f, 0.0f};
			OffscreenView.LetterboxAmount = 0.0f;
			OffscreenView.VignetteIntensity = 0.0f;

			const FSceneRenderOptions Options = BuildCleanBackdropOptions(World, BaseRenderOptions);
			ID3D11DeviceContext* Context = FRenderDevice::Get() ? FRenderDevice::Get()->GetContext() : nullptr;
			FScopedRenderTargetBackup TargetBackup(Context);

			FSceneViewTargets TempTargets;
			FSceneRenderData TempRenderData;
			if (!TempTargets.Resize(RenderW, RenderH))
				return nullptr;

			FSceneRenderer SceneRenderer(&World, OffscreenView, TempRenderData);
			SceneRenderer.InitViews(Renderer, Options);
			if (!SceneRenderer.Render(Renderer, TempTargets, Options))
				return nullptr;

			UTexture2D* BackdropRaw = FPhotoCapture::CreateCroppedTexture(TempTargets.GetFrontSceneColor(), CropFrame, bGrayscale);
			return TSharedPtr<UTexture2D>(BackdropRaw);
		});
}
} // namespace PhotoBackdropCapture
