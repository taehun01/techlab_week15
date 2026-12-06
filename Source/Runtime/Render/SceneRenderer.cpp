#include "EnginePCH.h"
#include "Render/SceneRenderer.h"
#include "Core/Console/ConsoleManager.h"
#include "Render/Renderer.h"
#include "Render/SceneLightResources.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/SceneViewTargets.h"
#include "Render/RenderResourceManager.h"
#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor/PortalActor.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "Serialization/JsonArchive.h"
#include "Tasks/Tasks.h"
#include "Core/Stats/LightweightStats.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SceneManagement.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkySphereComponent.h"
#include "Render/PostProcess/DOFRenderer.h"
#include "Render/PostProcess/HeightFogRenderer.h"
#include "Render/PostProcess/CameraOverlayRenderer.h"
#include "Render/PostProcess/FXAARenderer.h"
#include "Render/PostProcess/ToneMapData.h"
#include "Render/PostProcess/ExposureMeterRenderer.h"
#include "Render/PostProcess/LensFlareRenderer.h"
#include "Render/DecalData.h"
#include "Render/SkyboxRenderer.h"
#include "Text/TextRenderer.h"
#include "UObject/UObjectIterator.h"
#include "Render/GPUStats.h"
#include "Landscape/LandscapeComponentSceneProxy.h"
#include "Landscape/LandscapeComponent.h"

#include <cmath>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <utility>

DECLARE_CYCLE_STAT("Frustum Cull", STAT_FrustumCull);
DECLARE_CYCLE_STAT("Gather Elements", STAT_GatherElements);
DECLARE_CYCLE_STAT("Decal Pass", STAT_DecalPass);
DECLARE_CYCLE_STAT("Decal Gather Items", STAT_DecalGatherItems);
DECLARE_CYCLE_STAT("Decal Draw", STAT_DecalDraw);

namespace
{
	std::atomic<uint32> GCascadeCount{4};
	std::atomic<float> GCascadeLogRatio{0.8f};
	bool GLandscapeFrustumCulling = true;
	FAutoConsoleCommand GLandscapeFrustumCullingCommand(
	    "r.Landscape.FrustumCulling", "r.Landscape.FrustumCulling [0|1]",
	    "Toggle Landscape frustum culling in all views for stat comparison",
	    ConsoleUtils::MakeBoolToggle("r.Landscape.FrustumCulling", GLandscapeFrustumCulling), true);

	const FLandscapeComponentSceneProxy* GetLandscapeProxy(const FPrimitiveSceneProxy* Proxy)
	{
		return Cast<ULandscapeComponent>(Proxy->GetComponent())
		    ? static_cast<const FLandscapeComponentSceneProxy*>(Proxy) : nullptr;
	}

	TSharedPtr<const FLandscapeViewLODData> PrepareLandscapeLODs(const FScene& Scene,
	    const FViewContext& View, FSceneRenderData& Data)
	{
		const auto Options = LandscapeRender::GetDebugOptions(&Scene, View.ViewIndex);
		const auto Current = FLandscapeComponentSceneProxy::BuildViewLODs(Scene, View);
		bool bCapture = false;
		const auto Effective = Data.LandscapeLODState.Update(&Scene, Current, Options, bCapture);
		Data.LandscapeDebugViewIndex = View.ViewIndex;
		if (bCapture)
			FLog::Log(ELogVerbosity::Info, "Landscape View {}: captured {} components (continuous LODs, including culled neighbors).",
			    View.ViewIndex, Effective->Components.size());
		return Effective;
	}

	struct FDecalItemRef
	{
		const FPrimitiveSceneProxy* Proxy;
		uint32 Batch;
		uint32 Item;
	};

	FRenderGraphRasterPassDesc MakeViewportPass(const std::string& Name, FRenderGraphTextureRef Color,
	                                            FRenderGraphTextureRef DepthTarget = {},
	                                            ERenderGraphLoadAction DepthLoad = ERenderGraphLoadAction::Load)
	{
		FRenderGraphRasterPassDesc Pass{};
		Pass.Name = Name;
		Pass.ColorAttachments = {{Color, ERenderGraphLoadAction::Load}};
		if (DepthTarget)
		{
			Pass.DepthAttachment = {DepthTarget, DepthLoad, 1.0f, 0};
		}
		return Pass;
	}

	bool AddOverlayPass(FRenderGraphBuilder& Graph, const char* Name,
	                    FRenderGraphTextureRef Color, FRenderGraphTextureRef Depth,
	                    const std::function<void()>& Draw,
	                    ERenderGraphLoadAction DepthLoad = ERenderGraphLoadAction::Load)
	{
		return !Draw || Graph.AddRasterPass(MakeViewportPass(Name, Color, Depth, DepthLoad), Draw);
	}

	bool CompareDecalItemRef(const FDecalItemRef& A, const FDecalItemRef& B)
	{
		return std::less<const FPrimitiveSceneProxy*>()(A.Proxy, B.Proxy);
	}

	bool CompareDecalItemRefProxy(const FDecalItemRef& Ref, const FPrimitiveSceneProxy* Proxy)
	{
		return std::less<const FPrimitiveSceneProxy*>()(Ref.Proxy, Proxy);
	}

	// 포탈 원판을 화면 경계로 잘라 NDC에서 차지하는 면적을 근사한다.
	float EstimatePortalScreenArea(const FMatrix& LocalToClip, float Radius)
	{
		// 창 셰이더처럼 카메라 근평면 앞의 원판도 면적 계산에 포함한다.
		const FVector4 ClipPlanes[] = {{0, 0, 0, 1}, {1, 0, 0, 1}, {-1, 0, 0, 1},
		                               {0, 1, 0, 1}, {0, -1, 0, 1}, {0, 0, -1, 1}};
		constexpr int32 SegmentCount = 16;
		constexpr int32 PlaneCount = sizeof(ClipPlanes) / sizeof(ClipPlanes[0]);
		constexpr int32 MaxVertices = SegmentCount + PlaneCount;
		FVector4 Polygon[MaxVertices], ClippedPolygon[MaxVertices];
		FVector4* Input = Polygon;
		FVector4* Output = ClippedPolygon;
		int32 Count = SegmentCount;
		for (int32 Segment = 0; Segment < SegmentCount; ++Segment)
		{
			const float Angle = Segment * (6.28318530718f / SegmentCount);
			Input[Segment] = FVector4(std::cos(Angle) * Radius, std::sin(Angle) * Radius, 0.0f, 1.0f) * LocalToClip;
		}

		for (int32 PlaneIndex = 0; PlaneIndex < PlaneCount; ++PlaneIndex)
		{
			const FVector4& Plane = ClipPlanes[PlaneIndex];
			const float Minimum = PlaneIndex == 0 ? 0.0001f : 0.0f;
			int32 OutputCount = 0;
			FVector4 Previous = Input[Count - 1];
			float PreviousDistance = Previous.Dot(Plane) - Minimum;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FVector4& Current = Input[Index];
				const float Distance = Current.Dot(Plane) - Minimum;
				if ((PreviousDistance < 0.0f && Distance > 0.0f) || (PreviousDistance > 0.0f && Distance < 0.0f))
					Output[OutputCount++] = Previous + (Current - Previous) * (PreviousDistance / (PreviousDistance - Distance));
				if (Distance >= 0.0f)
					Output[OutputCount++] = Current;
				Previous = Current;
				PreviousDistance = Distance;
			}
			if (OutputCount < 3)
				return 0.0f;
			Count = OutputCount;
			std::swap(Input, Output);
		}

		float DoubleArea = 0.0f;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const FVector4& A = Input[Index];
			const FVector4& B = Input[(Index + 1) % Count];
			DoubleArea += (A.X / A.W) * (B.Y / B.W) - (A.Y / A.W) * (B.X / B.W);
		}
		return std::abs(DoubleArea) * 0.5f;
	}

	// D3D의 z >= 0 클리핑 면을 바꾸면서 화면의 X, Y와 W는 유지한다.
	bool SetPortalNearPlane(FMatrix& Projection, const FVector4& Plane)
	{
		const FMatrix InverseProjection = Projection.Inverse();
		float FarCornerDistance = 0.0f;
		for (float X : {-1.0f, 1.0f})
			for (float Y : {-1.0f, 1.0f})
				FarCornerDistance = std::max(FarCornerDistance, Plane.Dot(FVector4(X, Y, 1.0f, 1.0f) * InverseProjection));
		if (FarCornerDistance <= 0.0001f)
			return false;

		Projection.SetColumn(2, Plane * (1.0f / FarCornerDistance));
		return true;
	}

	// 입구에서 본 카메라 자세를 출구 뒤로 옮겨 메인 뷰와 같은 화면 좌표를 쓴다.
	bool MakePortalCaptureView(const FSceneView& MainView, const FVector& CaptureSourceLocation, const FMatrix& EntryToExit,
	                           const UCameraComponent& Exit, FSceneView& CaptureView)
	{
		const FVector ExitLocation = Exit.GetWorldLocation();
		FMatrix SourceCameraToWorld = MainView.ViewMatrix.Inverse();
		SourceCameraToWorld.SetOrigin(CaptureSourceLocation);
		const FMatrix CameraToWorld = SourceCameraToWorld * EntryToExit;

		CaptureView.ViewLocation = CameraToWorld.TransformPosition(FVector::ZeroVector);
		CaptureView.ViewRotation = MatrixToRotator(CameraToWorld);
		CaptureView.ViewForward = CameraToWorld.TransformVector(FVector(1.0f, 0.0f, 0.0f));
		CaptureView.ViewMatrix = CameraToWorld.Inverse();
		const FVector ExitNormal = Exit.GetWorldRotation().Quaternion().GetForwardVector();
		const FVector ClipNormal = CaptureView.ViewMatrix.TransformVector(ExitNormal);
		constexpr float ExitPlaneBias = 0.05f;
		const float ClipDistance = FVector::Dot(ExitNormal, CaptureView.ViewLocation - ExitLocation) - ExitPlaneBias;
		if (!SetPortalNearPlane(CaptureView.ProjectionMatrix, FVector4(ClipNormal, ClipDistance)))
			return false;

		CaptureView.ViewProjectionMatrix = CaptureView.ViewMatrix * CaptureView.ProjectionMatrix;
		CaptureView.Frustum = ExtractFrustumPlanes(CaptureView.ViewProjectionMatrix);
		const FVector CaptureOffset = CaptureSourceLocation - MainView.ViewLocation;
		for (FVector& Corner : CaptureView.FrustumCorners.Corners)
			Corner = EntryToExit.TransformPosition(Corner + CaptureOffset);
		return true;
	}

}

TUniquePtr<FSceneViewTargets> FSceneRenderer::CaptureMapArrival(FRenderer* Renderer, const FSceneView& MainView,
	const FSceneRenderOptions& Options, const FString& MapPath, const FVector& LocalCameraOffset, uint32 Width, uint32 Height)
{
	// Render the destination without starting its gameplay. The normal travel path owns the actual map change.
	const auto DestroyPreview = [](UWorld* Preview) { GEngine->DestroyWorld(Preview); };
	std::unique_ptr<UWorld, decltype(DestroyPreview)> Preview(UWorld::CreateWorld(EWorldType::EditorPreview, false), DestroyPreview);
	if (!Preview || !FJsonArchive::LoadWorld(Preview.get(), MapPath))
		return nullptr;

	const APlayerStart* Start = nullptr;
	for (const AActor* Actor : Preview->GetPersistentLevel()->GetActors())
	{
		if (const auto* Candidate = Cast<APlayerStart>(Actor))
		{
			if (!Start || Candidate->PlayerStartTag.IsNone())
				Start = Candidate;
			if (Candidate->PlayerStartTag.IsNone())
				break;
		}
	}

	const FRotator Rotation(0.0f, Start ? Start->GetActorRotation().Yaw : 0.0f, 0.0f);
	const FVector EffectiveCameraOffset = LocalCameraOffset.SizeSquared() > SMALL_NUMBER
		? LocalCameraOffset
		: FVector(0.0f, 0.0f, 65.0f);
	const FVector Location = (Start ? Start->GetActorLocation() : FVector::ZeroVector) +
	    Rotation.Quaternion().RotateVector(EffectiveCameraOffset);
	FSceneView ArrivalView = MainView;
	ArrivalView.PhotoFilterStyle = EMaterialRenderStyle::Default;
	ArrivalView.FirstPersonPropOwner = nullptr;
	ArrivalView.ViewIndex = INDEX_NONE;
	ArrivalView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(Width), static_cast<float>(Height)};
	ArrivalView.bGameView = true;
	ArrivalView.ViewLocation = Location;
	ArrivalView.ViewRotation = Rotation;
	ArrivalView.ViewForward = Rotation.Quaternion().GetForwardVector();
	ArrivalView.ViewMatrix = FTransform(Rotation, Location).GetLocalMatrix().Inverse();
	ArrivalView.ViewProjectionMatrix = ArrivalView.ViewMatrix * ArrivalView.ProjectionMatrix;
	ArrivalView.Frustum = ExtractFrustumPlanes(ArrivalView.ViewProjectionMatrix);
	ArrivalView.FrustumCorners = GenerateFrustumCorners(ArrivalView.ViewProjectionMatrix.Inverse());

	auto Targets = MakeUnique<FSceneViewTargets>();
	if (!Targets->Resize(Width, Height, ETextureFormat::R16G16B16A16_Float))
		return nullptr;
	FSceneRenderData RenderData;
	FSceneRenderer Capture(Preview.get(), ArrivalView, RenderData, true);
	Capture.bMapArrivalCapture = true;
	Capture.PortalSkyViewProjection = ArrivalView.ViewProjectionMatrix;
	Preview->GetScene().UpdateAllTransforms();
	Capture.InitViews(Renderer, Options);
	return Capture.Render(Renderer, *Targets, Options) ? std::move(Targets) : nullptr;
}

bool FSceneRenderer::SetCascadeCount(uint32 Count)
{
	if (Count < 1 || Count > FSceneRenderData::MaxCascadeShadowCount)
		return false;
	GCascadeCount.store(Count, std::memory_order_relaxed);
	return true;
}

uint32 FSceneRenderer::GetCascadeCount()
{
	return GCascadeCount.load(std::memory_order_relaxed);
}

bool FSceneRenderer::SetCascadeLogRatio(float Ratio)
{
	if (!std::isfinite(Ratio) || Ratio < 0.0f || Ratio > 1.0f)
		return false;
	GCascadeLogRatio.store(Ratio, std::memory_order_relaxed);
	return true;
}

float FSceneRenderer::GetCascadeLogRatio()
{
	return GCascadeLogRatio.load(std::memory_order_relaxed);
}

// 생성자
FSceneRenderer::FSceneRenderer(UWorld* InWorld, const FSceneView& InView, FSceneRenderData& InRenderData, bool bInPortalCapture)
    : World(InWorld), View(InView), RenderData(InRenderData), bPortalCapture(bInPortalCapture)
{
	CachedViewContext = View.ToViewContext();
}

// 구체와 절두체 평면 교차 판별
bool FSceneRenderer::IntersectSphereFrustum(const FVector4& PositionRadius, const FPlane (&Planes)[6]) const
{
	const float Radius = PositionRadius.W;
	for (const FPlane& Plane : Planes)
	{
		const float Distance = Plane.Normal.X * PositionRadius.X +
		                       Plane.Normal.Y * PositionRadius.Y +
		                       Plane.Normal.Z * PositionRadius.Z + Plane.Distance;

		if (Distance < -Radius)
		{
			return false;
		}
	}
	return true;
}

// 이 월드에 놓인 SkySphere 컴포넌트 중 텍스처가 지정된 첫 번째의 파노라마를 쓴다. 없으면 nullptr.
FTexture2D* FSceneRenderer::FindLevelSkyTexture() const
{
	if (!World)
		return nullptr;

	for (TObjectIterator<USkySphereComponent> Sky; Sky; ++Sky)
	{
		if (!Sky || !Sky->IsRegistered() || !Sky->IsShown(View.bGameView) || !Sky->GetOwner() ||
		    Sky->GetOwner()->GetWorld() != World)
			continue;

		UTexture2D* Panorama = Sky->GetPanorama();
		if (Panorama && Panorama->GetResource() && Panorama->GetResource()->GetSRV())
			return Panorama->GetResource();
	}
	return nullptr;
}

// 아래 두 함수는 UEditorEngine의 같은 이름 함수 본문이다. TargetWorld·SceneView 대신 멤버 World·View를 쓴다.
bool FSceneRenderer::RenderHeightFog(FRenderer* Renderer, FTexture2D* DepthTarget, FTexture2D* ColorTarget)
{
	FHeightFogRenderer* FogRenderer = Renderer->GetHeightFog();
	if (!World || !FogRenderer || !DepthTarget || !ColorTarget || !View.bIsPerspective)
		return false;

	for (TObjectIterator<UExponentialHeightFogComponent> Fog; Fog; ++Fog)
	{
		if (!Fog || !Fog->IsRegistered() || !Fog->IsShown(View.bGameView) || !Fog->GetOwner() ||
		    Fog->GetOwner()->GetWorld() != World)
			continue;

		FHeightFogSetting Setting;
		Setting.FogDensity = Fog->GetFogDensity();
		Setting.FogHeightFalloff = Fog->GetFogHeightFalloff();
		Setting.FogHeight = Fog->GetFogHeight();
		Setting.FogColor = Fog->GetFogColor();
		Setting.StartDistance = Fog->GetStartDistance();
		Setting.FogMaxOpacity = Fog->GetFogMaxOpacity();
		Setting.FogCutoffDistance = Fog->GetFogCutoffDistance();
		if (FogRenderer->OnRender(View, DepthTarget, ColorTarget, Setting))
			return true;
	}
	return false;
}

void FSceneRenderer::RenderSceneText(FRenderer* Renderer)
{
	FTextRenderer* TextRenderer = Renderer->GetSceneText();
	if (!World || !TextRenderer)
		return;
	for (TObjectIterator<UTextRenderComponent> Text; Text; ++Text)
	{
		if (!Text || !Text->IsRegistered() || !Text->GetFont() || !Text->IsShown(View.bGameView) ||
		    !Text->GetOwner() || Text->GetOwner()->GetWorld() != World)
			continue;
		TextRenderer->OnRender(Text->GetText(), Text->GetWorldMatrix(), Text->GetTextSize(),
		                       *Text->GetFont(), View.ViewProjectionMatrix);
	}
}

// 메인 뷰에 들어온 포탈의 목적지 화면을 각각 HDR 타깃에 그린다.
void FSceneRenderer::PreparePortalWindows(FRenderer* Renderer, const FSceneRenderOptions& Options)
{
	PortalWindows.Reset();
	if (!Renderer || !Options.ShowFlags.StaticMeshes || Options.ShowFlags.VisualizeWorldNormal ||
	    Options.ShowFlags.VisualizeSceneDepth || View.bIsWireframe)
		return;

	const ULevel* Level = World->GetPersistentLevel();
	if (!Level)
		return;

	constexpr float MaxCaptureSize = 1024.0f;
	const float CaptureScale = std::min(1.0f, MaxCaptureSize / std::max(View.ViewRect.Width, View.ViewRect.Height));
	const uint32 CaptureWidth = static_cast<uint32>(std::max(1.0f, std::round(View.ViewRect.Width * CaptureScale)));
	const uint32 CaptureHeight = static_cast<uint32>(std::max(1.0f, std::round(View.ViewRect.Height * CaptureScale)));
	FSceneRenderOptions CaptureOptions = Options;
	CaptureOptions.ShowFlags = FEngineShowFlags(EShowFlagInitMode::Game);
	CaptureOptions.bUsePreviewSkybox = false;
	// 타일 깊이 복원은 X(전방)만으로 깊이가 정해지는 투영을 전제로 한다.
	CaptureOptions.LightCullingMode = ELightCullingMode::Off;
	const APlayerController* Controller = View.bGameView ? World->GetPlayerController() : nullptr;
	const APortalActor* ActivePortal = Controller ? Controller->ActivePortal.Get() : nullptr;
	struct FPortalCapture
	{
		APortalActor* Portal;
		FSceneView View;
		int32 WindowIndex;
	};
	TArray<FPortalCapture> Captures;
	int32 ShadowCaptureIndex = INDEX_NONE;
	float LargestScreenArea = 0.0f;
	const bool bSupportsPortalShadows = CaptureOptions.LightingModel != ELightingModel::Gouraud &&
	                                    CaptureOptions.LightingModel != ELightingModel::Unlit;
	for (AActor* Actor : Level->GetActors())
	{
		APortalActor* Portal = Cast<APortalActor>(Actor);
		if (!Portal || World->IsPendingDestroy(Portal))
			continue;

		const UStaticMeshComponent* VisualFrame = Portal->GetPhotoCutSource();
		if (!VisualFrame || !VisualFrame->IsRegistered() || !VisualFrame->IsShown(View.bGameView))
			continue;

		const FBox Bounds = VisualFrame->CalcBounds();
		const FVector Center = (Bounds.Min + Bounds.Max) * 0.5f;
		const float Radius = (Bounds.Max - Center).Size();
		if (!IntersectSphereFrustum(FVector4(Center.X, Center.Y, Center.Z, Radius), View.Frustum.Planes))
			continue;

		const FMatrix LocalToClip = Portal->GetWindowWorldMatrix() * View.ViewProjectionMatrix;
		const float WindowRadius = Portal->GetWindowRadius();
		const bool bOperational = Portal->IsOperational();
		const UCameraComponent* Camera = bOperational ? Portal->FindDestinationCamera() : nullptr;
		if (!Camera || !Camera->IsRegistered())
		{
			const auto& Cuts = Portal->PhotoWindowCuts;
			PortalWindows.Add({nullptr, LocalToClip, 0.0f, WindowRadius, EPortalWindowStyle::NoSignal, false,
			    {Cuts.GetData(), static_cast<size_t>(Cuts.Num())}});
			continue;
		}

		const float Expansion = Portal == ActivePortal ? Portal->GetWindowExpansion() : 0.0f;
		const bool bGrayscaleDestination = Portal->UsesGrayscaleWindow(*VisualFrame);
		if (Portal->bShowLockScreen)
		{
			FTexture2D* ArrivalColor = nullptr;
			if (Expansion > 0.0f && !Portal->NextMapPath.empty())
			{
				if (!Portal->bArrivalPreviewAttempted)
				{
					Portal->bArrivalPreviewAttempted = true;
					Portal->CaptureTargets = CaptureMapArrival(Renderer, View, CaptureOptions, Portal->NextMapPath,
					    Portal->LocalCameraOffset, CaptureWidth, CaptureHeight);
				}
				if (Portal->CaptureTargets)
					ArrivalColor = Portal->CaptureTargets->GetFrontSceneColor();
			}
			PortalWindows.Add({ArrivalColor, LocalToClip, Expansion, WindowRadius,
			    EPortalWindowStyle::Unlocked, bGrayscaleDestination});
			continue;
		}

		FSceneView CaptureView = View;
		CaptureView.PhotoFilterStyle = EMaterialRenderStyle::Default;
		CaptureView.FirstPersonPropOwner = nullptr;
		// 위치 보정이 끝날 때 창 안의 시점도 도착 시점에 고정한다.
		const FVector CaptureSourceLocation = Portal == ActivePortal
		    ? FMath::Lerp(View.ViewLocation, Portal->CrossingView.Location, Portal->GetApproachAlpha())
		    : View.ViewLocation;
		const FMatrix EntryToExit = Portal->GetEntryToExitTransform(CaptureSourceLocation, *Camera);
		if (!MakePortalCaptureView(View, CaptureSourceLocation, EntryToExit, *Camera, CaptureView))
			continue;
		CaptureView.ViewIndex = INDEX_NONE;
		CaptureView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(CaptureWidth), static_cast<float>(CaptureHeight)};
		CaptureView.bGameView = true;

		if (!Portal->CaptureTargets)
			Portal->CaptureTargets = MakeUnique<FSceneViewTargets>();
		FSceneViewTargets& CaptureTargets = *Portal->CaptureTargets;
		if (!CaptureTargets.Resize(CaptureWidth, CaptureHeight, ETextureFormat::R16G16B16A16_Float))
			continue;

		const int32 WindowIndex = PortalWindows.Add({nullptr, LocalToClip, Expansion, WindowRadius,
		    EPortalWindowStyle::Destination, bGrayscaleDestination});
		const int32 CaptureIndex = Captures.Add({Portal, std::move(CaptureView), WindowIndex});
		if (bSupportsPortalShadows)
		{
			const float DrawRadius = FRenderer::GetPortalWindowDrawRadius(LocalToClip, Expansion, WindowRadius);
			const float ScreenArea = EstimatePortalScreenArea(LocalToClip, DrawRadius);
			if (ScreenArea > LargestScreenArea)
			{
				LargestScreenArea = ScreenArea;
				ShadowCaptureIndex = CaptureIndex;
			}
		}
	}

	for (int32 Index = 0; Index < Captures.Num(); ++Index)
	{
		FPortalCapture& Pending = Captures[Index];
		APortalActor* Portal = Pending.Portal;
		FTexture2DArray* ShadowAtlas = Index == ShadowCaptureIndex
		    ? RenderData.ViewLightResources.GetOrCreatePortalShadowDepthAtlas() : nullptr;
		if (ShadowAtlas)
			Pending.View.DirectionalShadowCascadeLimit = 1;
		if (!Portal->CaptureRenderData)
			Portal->CaptureRenderData = MakeUnique<FSceneRenderData>();

		FSceneViewTargets& CaptureTargets = *Portal->CaptureTargets;
		FSceneRenderer Capture(World, Pending.View, *Portal->CaptureRenderData, true);
		Capture.PortalShadowDepthAtlas = ShadowAtlas;
		Capture.PortalSkyViewProjection = Pending.View.ViewMatrix * View.ProjectionMatrix;
		Capture.InitViews(Renderer, CaptureOptions);
		if (Capture.Render(Renderer, CaptureTargets, CaptureOptions))
			PortalWindows[Pending.WindowIndex].Color = CaptureTargets.GetFrontSceneColor();
	}
}

void FSceneRenderer::InitViews(FRenderer* Renderer, const FSceneRenderOptions& Options)
{
	bLightUploadSucceeded = false;
	if (!World)
	{
		RenderData.ResetFrame();
		return;
	}

	CachedViewContext.bShowSkeletalMesh = Options.ShowFlags.SkeletalMeshes;
	CachedViewContext.bShowParticles = Options.ShowFlags.Particles;

	if (!bPortalCapture)
	{
		PreparePortalWindows(Renderer, Options);
		// 게임 쪽(파티클 LOD 등)이 다음 Tick에서 카메라 거리를 알 수 있게 남긴다.
		World->AddRenderedViewLocation(View.ViewLocation);
	}

	// 월드 프리미티브 수집 및 절두체 컬링
	CachedViewContext.LandscapeLODs = PrepareLandscapeLODs(World->GetScene(), CachedViewContext, RenderData);
	GatherRenderPackets(World->GetScene(), RenderData, CachedViewContext, &View.Frustum, Renderer);
	RenderData.AmbientLight = World->GetScene().GetAmbientLight(View.bGameView);

	// 모든 프록시가 같은 FLightRenderParameters를 채우고, 종류는 Type으로만 구분한다.
	auto AddVisibleLight = [this](const FLightSceneProxy* Light)
	{
		FLightRenderParameters Parameters{};
		Light->GetLightShaderParameters(Parameters);
		const int32 Index = RenderData.VisibleLights.Add(Parameters);
		RenderData.VisibleLightProxies.Add(Light);
		if (Light->GetLightComponent() == RenderData.PreviewLight)
			RenderData.PreviewLightIndex = Index;
	};

	const FScene& Scene = World->GetScene();
	for (const FDirectionalLightSceneProxy* Light : Scene.GetDirectionalLights())
	{
		if (!Light->IsEnabled() || !Light->IsShown(View.bGameView))
			continue;
		AddVisibleLight(Light);
	}

	for (const FLocalLightSceneProxy* Light : Scene.GetLocalLights())
	{
		if (!Light->IsEnabled() || !Light->IsShown(View.bGameView))
			continue;
		AddVisibleLight(Light);
	}

	RenderData.Commit(bLightUploadSucceeded);

	// 씬 전환 미리보기는 한 번만 그리므로 실제 도착 뷰와 같은 그림자 아틀라스를 쓴다.
	const bool bUseSceneShadowAtlas = !bPortalCapture || bMapArrivalCapture;
	if (bUseSceneShadowAtlas || PortalShadowDepthAtlas)
	{
		InitDynamicShadows(Options);
		if (bUseSceneShadowAtlas)
			RenderData.ViewLightResources.CreateShadowDepthAtlasIfNeed(RenderData.ShadowAtlasSliceCount);
		// 그림자 맵이 생긴 광원에 마스크 채널을 주고 광원 데이터를 다시 올린다.
		FinalizeShadowLights(Options);
	}
}

bool FSceneRenderer::BindForwardLighting(FRenderer* Renderer, const FSceneRenderOptions& Options, FTexture2D* ShadowMask)
{
	FSceneLightResources& LightResources = RenderData.ViewLightResources;

	FConstantBuffer* ForwardConstants = LightResources.GetForwardConstants();

	if (!bLightUploadSucceeded || !ForwardConstants)
	{
		return false;
	}

	FPipelineState* BasePSO = FRenderResourceManager::GetPSO(EPSOType::StaticMesh_Forward);
	FShaderProgram* Program = FRenderResourceManager::GetForwardShaderProgram(Options.LightingModel);
	if (!BasePSO || !Program)
	{
		return false;
	}

	FForwardLightingConstants Constants{};

	Constants.Ambient = RenderData.AmbientLight;
	Constants.CameraPosition = FVector4(View.ViewLocation.X, View.ViewLocation.Y, View.ViewLocation.Z, 1.0f);

	std::memcpy(Constants.LightCounts, RenderData.LightParameterCounts, sizeof(RenderData.LightParameterCounts));
	std::memcpy(Constants.LightOffsets, RenderData.LightParameterOffsets, sizeof(RenderData.LightParameterOffsets)); // LightOffset은 각 조명별로 시작하는 위치

	RenderCommand::UpdateBufferData(ForwardConstants, &Constants, sizeof(Constants));
	RenderCommand::BindConstantBuffer(1, ForwardConstants, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	// 광원 채널(ShadowMapChannel)로 읽는 그림자 마스크. 없으면 셰이더가 그림자 없음(1)으로 본다.
	RenderCommand::BindShaderResource(13, ShadowMask, EShaderBindFlagBits::Pixel);

	FForwardLightTileGrid& Tiles = LightResources.GetTiles();
	Tiles.PreparePixelShader(Renderer, bTilesBuilt);
	RenderCommand::BindConstantBuffer(3, Tiles.GetPixelConstants(), EShaderBindFlagBits::Pixel);
	const std::array<FStructuredBuffer*, 3> TileBuffers = Tiles.GetPixelResources();
	RenderCommand::BindShaderResource(9, TileBuffers[0], EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(10, TileBuffers[1], EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(12, TileBuffers[2], EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(8, RenderData.HasLights() && LightResources.GetSceneLights() && LightResources.GetSceneLights()->GetSRV() ? LightResources.GetSceneLights() : nullptr, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);

	RenderCommand::BindSamplerState(1, ESamplerState::LinearClamp, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);

	return true;
}

void FSceneRenderer::UnbindForwardLighting(FRenderer* Renderer)
{
	RenderCommand::UnbindShaderResources(9, 2, EShaderBindFlagBits::Pixel);
	RenderCommand::BindConstantBuffer(3, nullptr, EShaderBindFlagBits::Pixel);
	RenderCommand::UnbindShaderResources(12, 2, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	RenderData.ViewLightResources.GetTiles().ResetPixelState();
	RenderCommand::UnbindShaderResources(8, 1, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	RenderCommand::UnbindShaderResources(11, 1, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
}

bool FSceneRenderer::AddWorldNormalPass(FRenderGraphBuilder& Graph, FRenderer* Renderer,
                                        FSceneViewTargets& Targets, const FSceneRenderOptions& Options)
{
	const FRenderGraphTextureRef SceneColor = Graph.ImportTexture(Targets.GetFrontSceneColor(), "SceneColor");
	const FRenderGraphTextureRef Depth = Graph.ImportTexture(Targets.Depth.get(), "SceneDepth");
	if (!SceneColor || !Depth)
		return false;

	FRenderGraphRasterPassDesc Pass{};
	Pass.Name = "WorldNormal";
	Pass.ColorAttachments = {{SceneColor, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 1.0f}}};
	Pass.DepthAttachment = {Depth, ERenderGraphLoadAction::Clear, 1.0f, 0};
	return Graph.AddRasterPass(std::move(Pass), [this, Renderer, bDrawPrimitives = Options.ShowFlags.StaticMeshes]
	                           {
			if (!bDrawPrimitives) return;
			FMeshPassProcessor Processor;
			TArray<FMeshDrawBatch> Batches;
			bCorePassSucceeded = Processor.Build(View, RenderData.RenderQueue,
				&RenderData, EMeshPassType::WorldNormal, Batches);
			if (bCorePassSucceeded)
				Renderer->DrawMeshes(Batches, &RenderData.RenderStats); });
}

bool FSceneRenderer::AddCorePasses(FRenderGraphBuilder& Graph, FRenderer* Renderer, FSceneViewTargets& Targets,
                                   const FSceneRenderOptions& Options, const FScenePassCallbacks& Callbacks)
{
	if (!World || !Renderer || !Targets.GetFrontSceneColor() || !Targets.Depth)
		return false;
	const uint32 Width = Targets.GetFrontSceneColor()->GetWidth();
	const uint32 Height = Targets.GetFrontSceneColor()->GetHeight();
	if (!Width || !Height || !Targets.IsValidFor(Width, Height))
		return false;

	bCorePassSucceeded = true;
	bTilesBuilt = false;
	if (Options.ShowFlags.VisualizeWorldNormal)
		return AddWorldNormalPass(Graph, Renderer, Targets, Options);

	const FRenderGraphTextureRef SceneColor = Graph.ImportTexture(Targets.GetFrontSceneColor(), "SceneColor"); // Texture Handle 리턴 해줌
	const FRenderGraphTextureRef Depth = Graph.ImportTexture(Targets.Depth.get(), "SceneDepth");
	if (!SceneColor || !Depth)
		return false;

	const FRenderGraphTextureDesc HDRDesc{Width, Height, ETextureFormat::R16G16B16A16_Float};

	FRenderGraphTextureRef FinalColor = bPortalCapture ? SceneColor : Graph.CreateTexture(HDRDesc, "LightingHDR");
	if (!FinalColor)
	{
		return false;
	}

	PrepareDrawData(Renderer, RenderData);

	// 스카이 배경을 물체보다 먼저 HDR 타깃에 깐다. 이 패스가 LightingHDR을 Clear하고, 포워드 패스는 Load로 그 위에 그린다.
	// 우선순위: 에셋 에디터 미리보기 하늘 > 레벨의 SkySphere 컴포넌트 > 기본 하늘(Sky.hdr)
	FSkyboxRenderer* PreviewSkybox = Renderer->GetPreviewSkybox();
	FSkyboxRenderer* Skybox = nullptr;
	FTexture2D* LevelSkyTexture = nullptr;
	if (Options.bUsePreviewSkybox && PreviewSkybox && PreviewSkybox->IsValid())
	{
		Skybox = PreviewSkybox;
	}
	else
	{
		Skybox = Renderer->GetSkybox();
		LevelSkyTexture = FindLevelSkyTexture();
	}
	// 직교 뷰에서는 스카이를 그리지 않는다.
	const bool bDrawSkybox = Skybox && Skybox->CanRender(LevelSkyTexture) && View.bIsPerspective;
	if (bDrawSkybox)
	{
		// 하늘 방향은 기울어진 원평면의 영향을 받지 않는다.
		const FMatrix SkyViewProjection = bPortalCapture ? PortalSkyViewProjection : View.ViewProjectionMatrix;
		FRenderGraphRasterPassDesc Sky{};
		Sky.Name = "Skybox";
		Sky.ColorAttachments = {
		    {FinalColor, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 1.0f}}};
		if (!Graph.AddRasterPass(std::move(Sky), [this, Skybox, LevelSkyTexture, SkyViewProjection]
		                         {
				if (bCorePassSucceeded)
					Skybox->OnRender(SkyViewProjection, View.ViewLocation, LevelSkyTexture); }))
			return false;
	}

	// 할당된 그림자 맵마다 Caster 깊이를 아틀라스에 그린다.
	FTexture2D* ShadowDepthAtlas = PortalShadowDepthAtlas ? PortalShadowDepthAtlas : RenderData.ViewLightResources.GetShadowDepthAtlas();
	const bool bAnyShadowAllocated = std::any_of(RenderData.ProjectedShadows.begin(), RenderData.ProjectedShadows.end(),
	                                             [](const TUniquePtr<FProjectedShadowInfo>& Shadow)
	                                             { return Shadow->bAllocated; });
	FRenderGraphTextureRef ShadowAtlasRef{}; // Projection 패스가 읽는다
	if (ShadowDepthAtlas && bAnyShadowAllocated)
	{
		const FRenderGraphTextureRef AtlasRef = Graph.ImportTexture(ShadowDepthAtlas, "ShadowDepthAtlas");
		if (!AtlasRef)
			return false;
		ShadowAtlasRef = AtlasRef;

		FRenderGraphRasterPassDesc ShadowDepths{};
		ShadowDepths.Name = "ShadowDepths";
		ShadowDepths.DepthAttachment = {AtlasRef, ERenderGraphLoadAction::Clear, 1.0f, 0}; // 단계 8에서 Load로
		if (!Graph.AddRasterPass(std::move(ShadowDepths), [this, Renderer, &Graph, AtlasRef]
		                         {
				SCOPED_GPU_STAT(GPUStats::STAT_GPU_ShadowDepths);
				RenderShadowDepthMaps(Renderer, static_cast<FTexture2DArray*>(Graph.Resolve(AtlasRef))); }))
			return false;
	}

	const FPipelineState* OutlinePipeline = FRenderResourceManager::GetPSO(EPSOType::MaterialOutline);
	FRenderGraphTextureRef OutlineMask{};
	{ // Opaque forward rendering
		ForwardBatches.Reset();
		if (Options.ShowFlags.StaticMeshes)
		{
			FMeshPassProcessor Processor;
			if (!Processor.Build(View, RenderData.RenderQueue, &RenderData,
			                     EMeshPassType::Forward, ForwardBatches, Options.LightingModel))
				return false;
			if (OutlinePipeline && OutlinePipeline->Shader &&
			    std::any_of(ForwardBatches.begin(), ForwardBatches.end(),
			                [](const FMeshDrawBatch& Batch) { return Batch.bDrawOutline; }))
			{
				OutlineMask = Graph.CreateTexture({Width, Height, ETextureFormat::R32G32_Float}, "MaterialOutlineMask");
				if (!OutlineMask)
					return false;
			}
		}
		// 현재 업로드된 광원 정보를 기존 그리드에 전달한다.
		FForwardLightTileGrid& Tiles = RenderData.ViewLightResources.GetTiles();
		FStructuredBuffer* SceneLights = RenderData.ViewLightResources.GetSceneLights();
		FForwardLightingConstants GridLighting{};
		std::memcpy(GridLighting.LightCounts, RenderData.LightParameterCounts, sizeof(RenderData.LightParameterCounts));
		std::memcpy(GridLighting.LightOffsets, RenderData.LightParameterOffsets, sizeof(RenderData.LightParameterOffsets));

		// 픽셀 조명 경로에서만 목록을 사용한다.
		const ELightCullingMode CullingMode = !View.bIsWireframe && Options.LightingModel != ELightingModel::Gouraud &&
		                                              Options.LightingModel != ELightingModel::Unlit
		                                          ? Options.LightCullingMode
		                                          : ELightCullingMode::Off;

		// Off도 이번 프레임의 화면 정보와 입력 광원 개수를 갱신한다.
		bool bUseDepthPrepass = false;
		const bool bGridPrepared = Options.ShowFlags.StaticMeshes && bLightUploadSucceeded &&
		                           Tiles.PrepareBuild(View, GridLighting, SceneLights, Targets.Depth.get(), CullingMode);

		const bool bNeedsLightCulling = bGridPrepared && CullingMode != ELightCullingMode::Off && (RenderData.HasSpotLights() || RenderData.HasPointLights());
		// 그림자 마스크는 장면 깊이로 Projection하므로 프리패스가 필요하다. Gouraud는 FinalizeShadowLights가 채널을 주지 않는다.
		const bool bForwardShadows = Options.ShowFlags.StaticMeshes && ShadowAtlasRef && !ShadowedLights.IsEmpty();
		if (bNeedsLightCulling || bForwardShadows)
		{
			FPipelineState* DepthPipeline = FRenderResourceManager::GetPSO(EPSOType::StaticMesh_DepthOnly);
			if (!DepthPipeline || !DepthPipeline->Shader || !DepthPipeline->Shader->PixelShader)
				return false;
			bUseDepthPrepass = true;

			// 기존 프리패스를 유지해 ForwardOpaque에서 깊이를 재사용한다.
			FRenderGraphRasterPassDesc Prepass{};
			Prepass.Name = "DepthPrepass";
			Prepass.DepthAttachment = {Depth, ERenderGraphLoadAction::Clear, 1.0f, 0};
			if (!Graph.AddRasterPass(std::move(Prepass), [this, Renderer, DepthPipeline]
			                         {
					if (ForwardBatches.IsEmpty()) return;

					// 실제 메시 패스와 같은 VS를 사용해 깊이 계산을 일치시킨다.
					// 같은 객체를 공유하면 마지막 VS로 덮어써지므로 정점 타입마다 프로그램을 나눈다
					TArray<FShaderProgram> DepthPrograms;
					DepthPrograms.Reserve(static_cast<int32>(EVertexFactoryType::Count));
					for (int32 Index = 0; Index < static_cast<int32>(EVertexFactoryType::Count); ++Index)
						DepthPrograms.Add(FShaderProgram(nullptr, DepthPipeline->Shader->PixelShader));
					FShaderProgram* UnlitBase = FRenderResourceManager::GetForwardShaderProgram(ELightingModel::Unlit);
					FShaderProgram* UnlitFilmSliceBase = FRenderResourceManager::GetForwardShaderProgram(
					    ELightingModel::Unlit, EMaterialRenderStyle::FilmSlice);
					TArray<FMeshDrawBatch> DepthBatches = ForwardBatches;
					for (FMeshDrawBatch& Batch : DepthBatches)
					{
						// 양면 머티리얼은 깊이도 양면으로 써야 Forward 패스의 깊이 비교와 맞는다
						const ERasterizerState OriginalRasterizer = Batch.Pipeline.RasterizerState;
						if (Batch.bIsMasked && UnlitBase)
						{
							// Masked 머티리얼은 알파 클립을 실행해 투명 픽셀의 깊이를 기록하지 않는다.
							// DepthPrepass는 LightCulling/ShadowProjection 이전이므로 반드시 Unlit 변형을 써야 한다.
							FShaderProgram* MaskedBase = (Batch.bDepthUsesOwnShader && UnlitFilmSliceBase)
							    ? UnlitFilmSliceBase
							    : UnlitBase;
							FShaderProgram* MaskedShader = FRenderResourceManager::ResolveShader(
							    MaskedBase, Batch.VertexFactory->GetType());
							Batch.Pipeline = *DepthPipeline;
							Batch.Pipeline.RasterizerState = OriginalRasterizer;
							if (MaskedShader)
								Batch.Pipeline.Shader = MaskedShader;
						}
						else
						{
							FShaderProgram& Program = DepthPrograms[static_cast<int32>(Batch.VertexFactory->GetType())];
							Program.VertexShader = Batch.Pipeline.Shader->VertexShader;
							Batch.Pipeline = *DepthPipeline;
							Batch.Pipeline.RasterizerState = OriginalRasterizer;
							Batch.Pipeline.Shader = &Program;
						}
					}
					SCOPED_GPU_STAT(GPUStats::STAT_GPU_DepthPrepass);
					Renderer->DrawMeshes(DepthBatches); }))
				return false;
		}

		// 그림자 광원마다 배정된 채널(R~A)에 Projection한다. 한 픽셀에서 겹치는 그림자 광원은 서로 다른 채널을 받는다.
		FRenderGraphTextureRef ForwardShadowMask{};
		if (bForwardShadows)
		{
			ForwardShadowMask = Graph.CreateTexture({Width, Height, ETextureFormat::R8G8B8A8_UNorm}, "ScreenShadowMask");
			if (!ForwardShadowMask)
				return false;

			FRenderGraphRasterPassDesc Projection{};
			Projection.Name = "ShadowProjection";
			Projection.ReadTextures = {Depth, ShadowAtlasRef}; // t0 장면 깊이, t1 깊이 아틀라스
			Projection.ColorAttachments = {{ForwardShadowMask, ERenderGraphLoadAction::Clear, {1.0f, 1.0f, 1.0f, 1.0f}}};
			if (!Graph.AddRasterPass(std::move(Projection), [this, Width, Height]
			                         {
					if (!bCorePassSucceeded) return;
					for (const FShadowedLight& Light : ShadowedLights)
						RenderShadowProjectionsForLight(RenderData.VisibleLightInfos[Light.LightId], Light.Channel, Width, Height);
					RenderCommand::BindConstantBuffer(0, nullptr, EShaderBindFlagBits::Pixel); }))
				return false;
		}

		if (bNeedsLightCulling)
		{
			// 선택한 알고리즘에 맞는 컴퓨트 패스를 등록한다.
			FRenderGraphComputePassDesc Culling{};
			Culling.Name = "TileLightCulling";
			Culling.ReadResources = {SceneLights->GetBuffer()};

			const std::array<ID3D11Resource*, 4> Writes = Tiles.GetWriteResources();
			Culling.WriteResources.assign(Writes.begin(), Writes.end());
			if (!Graph.AddComputePass(std::move(Culling),
			                          [this, Renderer, SceneLights, DepthTexture = Targets.Depth.get()]
			                          {
				                          if (bCorePassSucceeded)
					                          bTilesBuilt = RenderData.ViewLightResources.GetTiles().ExecuteBuild(Renderer, DepthTexture, SceneLights);
			                          }))
				return false;
		}
		FRenderGraphRasterPassDesc Forward{};
		Forward.Name = "ForwardOpaque";
		// Invert display gamma so the orthographic background displays as #232323.
		const float Background = View.bIsPerspective ? 0.0f : (Options.bGammaCorrection ? std::pow(35.0f / 255.0f, std::max(Options.DisplayGamma, 0.01f)) : 35.0f / 255.0f);
		Forward.ColorAttachments = {
		    {FinalColor, bDrawSkybox ? ERenderGraphLoadAction::Load : ERenderGraphLoadAction::Clear, {Background, Background, Background, 1.0f}}};
		if (OutlineMask)
			Forward.ColorAttachments.push_back({OutlineMask, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 0.0f}});
		Forward.DepthAttachment = {Depth, bUseDepthPrepass ? ERenderGraphLoadAction::Load : ERenderGraphLoadAction::Clear, 1.0f, 0};
		if (!Graph.AddRasterPass(std::move(Forward), [this, Renderer, &Graph, LightingOptions = Options, bUseDepthPrepass, ForwardShadowMask]
		                         {
			if (!LightingOptions.ShowFlags.StaticMeshes) return;
			bCorePassSucceeded = BindForwardLighting(Renderer, LightingOptions, ForwardShadowMask ? Graph.Resolve(ForwardShadowMask) : nullptr);
			if (!bCorePassSucceeded) return;
			if (bUseDepthPrepass)
			{
				for (FMeshDrawBatch& Batch : ForwardBatches)
				{
					Batch.Pipeline.DepthStencilState = EDepthStencilState::PrepassReadOnly;
				}
			}
			SCOPED_GPU_STAT(GPUStats::STAT_GPU_ForwardOpaque);
			Renderer->DrawMeshes(ForwardBatches, &RenderData.RenderStats);

			// 언리얼 본 가중치 히트맵: 활성화된 스켈레탈 메시 위에 와이어프레임 오버레이를 한 번 더 그린다.
			if (!View.bIsWireframe)
			{
				TArray<FMeshDrawBatch> HeatmapWireBatches;
				for (const FMeshDrawBatch& SrcBatch : ForwardBatches)
				{
					FMeshDrawBatch WireBatch = SrcBatch;
					WireBatch.Items.Reset();
					for (const FMeshDrawBatch::FItem& SrcItem : SrcBatch.Items)
					{
						if (SrcItem.ObjectDataSize < sizeof(FForwardObjectConstants))
						{
							continue;
						}
						const auto* SrcConstants = reinterpret_cast<const FForwardObjectConstants*>(SrcItem.ObjectData.data());
						if (SrcConstants->ShadowFlags.Y > 0.5f)
						{
							FMeshDrawBatch::FItem WireItem = SrcItem;
							auto* WireConstants = reinterpret_cast<FForwardObjectConstants*>(WireItem.ObjectData.data());
							WireConstants->ShadowFlags.Z = 1.0f;
							WireBatch.Items.Add(std::move(WireItem));
						}
					}
					if (!WireBatch.Items.IsEmpty())
					{
						WireBatch.bForceWireframe = true;
						WireBatch.Pipeline.BlendState = EBlendState::AlphaBlend;
						WireBatch.Pipeline.DepthStencilState = EDepthStencilState::PrepassReadOnly;
						HeatmapWireBatches.Add(std::move(WireBatch));
					}
				}
				if (!HeatmapWireBatches.IsEmpty())
				{
					Renderer->DrawMeshes(HeatmapWireBatches);
				}
			}

			UnbindForwardLighting(Renderer); }))
			return false;

		if (Options.ShowFlags.Decals)
		{
			FRenderGraphRasterPassDesc Decal{};
			Decal.Name = "Decal";
			Decal.ColorAttachments = {{FinalColor, ERenderGraphLoadAction::Load, {0.0f, 0.0f, 0.0f, 1.0f}}};
			Decal.DepthAttachment = {Depth, ERenderGraphLoadAction::Load, 1.0f, 0};
			Decal.ReadTextures = {};
			Decal.Viewport = {};
			if (!Graph.AddRasterPass(std::move(Decal), [this, Renderer, bDecalCulling = Options.bDecalCulling,
			                                            bDecalNarrowCulling = Options.bDecalNarrowCulling, bDecalBVHCulling = Options.bDecalBVHCulling,
			                                            bDecalOBBTree = Options.bDecalOBBTree]
			                         {
					SCOPE_CYCLE_COUNTER(STAT_DecalPass);
					if (!bCorePassSucceeded || ForwardBatches.IsEmpty()) return;

					FPipelineState* DecalPipeline = FRenderResourceManager::GetPSO(EPSOType::Decal);
					FPipelineState* DecalAdditivePipeline = FRenderResourceManager::GetPSO(EPSOType::DecalAdditive);
					if (!DecalPipeline || !DecalPipeline->Shader) return;
					if (!DecalAdditivePipeline || !DecalAdditivePipeline->Shader) return;

					// 여기부터 패스 끝까지가 GPU 측정 구간이다. 위의 조기 return은 잴 것이 없으므로 제외한다.
					SCOPED_GPU_STAT(GPUStats::STAT_GPU_Decal);

					FConstantBuffer* Constants = Renderer->GetDecalConstants();
					TArray<FMeshDrawBatch> DecalBatches;
					DecalBatches.Reserve(ForwardBatches.Num());
					FDecalData Data{};

					const FScene& Scene = World->GetScene();
					RenderData.RenderStats.DecalCount = Scene.Decals.Num();

					TArray <UDecalComponent*> SortedDecals = Scene.Decals;
					std::sort(SortedDecals.begin(), SortedDecals.end(), CompareDecalSortOrder);

					TArray <FMeshDrawBatch> DecalHeaders;
					DecalHeaders.Reserve(ForwardBatches.Num());
					TArray <FDecalItemRef> ItemRefs;

					TArray <uint32> TouchedBatches;

					// ForwardBatches를 순회로 각 배치의 아이템 중 데칼을 받을 수 있는 아이템들 수집
					for (uint32 BatchIndex = 0; BatchIndex < static_cast<uint32>(ForwardBatches.Num()); BatchIndex++)
					{
						const FMeshDrawBatch& Src = ForwardBatches[BatchIndex];
						DecalHeaders.Add(Src);
						FMeshDrawBatch& Header = DecalHeaders.Last();
						Header.Items.Reset();
						Header.Sampler = ESamplerState::LinearClamp;

						// 데칼 셰이더에 이 정점 타입 변형이 없으면 받지 않는다. 헤더는 인덱스를 맞추려고 남긴다
						if (!FRenderResourceManager::ResolveShader(DecalPipeline->Shader, Src.VertexFactory->GetType())) continue;

						for (uint32 ItemIndex = 0; ItemIndex < static_cast<uint32>(Src.Items.Num()); ItemIndex++)
						{
							const FMeshDrawBatch::FItem& Item = Src.Items[ItemIndex];
							if (!Item.bReceivesDecals) continue;
							ItemRefs.Add({ Item.Proxy, BatchIndex, ItemIndex });
						}
					}

					std::sort(ItemRefs.begin(), ItemRefs.end(), CompareDecalItemRef);

					for (auto Decal : SortedDecals) {
						if (Decal->GetDecalTexture() == nullptr) continue;
						RenderData.RenderStats.DecalsRendered++;

						Decal->SetDecalViewProj();
						Data.Fade = Decal->GetFade();
						Data.bAdditive = Decal->IsAdditive() ? 1.0f : 0.0f;
						Data.VP = Decal->GetDecalVP();

						RenderCommand::UpdateBufferData(Constants, &Data, sizeof(Data));
						RenderCommand::BindConstantBuffer(1, Constants, EShaderBindFlagBits::Pixel);

						DecalBatches.Reset();
						TouchedBatches.Reset();
						uint32 ReceiverItems = 0;
						const FAABB DecalAABB = Decal->GetWorldAABB();
						const FOBB DecalOBB = Decal->GetWorldOBB();

						const FBox DecalBox{ DecalAABB.Center - DecalAABB.Extent, DecalAABB.Center + DecalAABB.Extent };

						// 아이템 하나 검사 
						const auto ConsiderItem = [&](const FDecalItemRef& Ref)
							{
								const FMeshDrawBatch::FItem& Item = ForwardBatches[Ref.Batch].Items[Ref.Item];
								RenderData.RenderStats.DecalItemsTested++;

								if (!bDecalBVHCulling && bDecalCulling) {
									RenderData.RenderStats.DecalBroadTests++;
									if (!IntersectAABB(DecalAABB, Item.Bounds)) return;
								}

								RenderData.RenderStats.DecalNarrowTested++;
								if (bDecalNarrowCulling && !IntersectOBBAABB(DecalOBB, Item.Bounds)) return;

								if (bDecalNarrowCulling && bDecalOBBTree && Item.Proxy && Item.Proxy->GetMesh()) {
									const FStaticMeshData& MeshData = Item.Proxy->GetMesh()->GetMeshData();
									FMatrix LocalToWorld = Item.Proxy->GetLocalToWorld();
									if (MeshData.OBBTree) {
										RenderData.RenderStats.DecalOBBTreeTested++;
										if (!MeshData.OBBTree->Intersects(DecalOBB, LocalToWorld)) return;
									}
									
								}

								FMeshDrawBatch& Header = DecalHeaders[Ref.Batch];
								if (Header.Items.IsEmpty()) TouchedBatches.Add(Ref.Batch);
								Header.Items.Add(Item);
							};

						// BVH 질의 후 index 하나씩 돌며 검사
						{
							SCOPE_CYCLE_COUNTER(STAT_DecalGatherItems);
							if (bDecalBVHCulling) {
								Scene.BVH.Query(
									[&](const FBox& Bounds) {
										RenderData.RenderStats.DecalBroadTests++;
										return UWorld::AreAABBsOverlapping(DecalBox, Bounds);
									},
									[&](FPrimitiveSceneProxy* Proxy) { 
										// BVH에서 얻은 Proxy를 ItemRefs에서 찾아서 ConsiderItem 호출
										auto it = std::lower_bound(ItemRefs.begin(), ItemRefs.end(), Proxy, CompareDecalItemRefProxy);
										while (it != ItemRefs.end() && it->Proxy == Proxy) {
											ConsiderItem(*it);
											++it;
										}
									});
							}
							else {
								for (const FDecalItemRef& Ref : ItemRefs) {
									ConsiderItem(Ref);
								}
							}
						}

						if (TouchedBatches.IsEmpty()) continue;
						std::sort(TouchedBatches.begin(), TouchedBatches.end());

						for (uint32 BatchIndex : TouchedBatches) {
							FMeshDrawBatch& Header = DecalHeaders[BatchIndex];
							Header.Pipeline = Decal->IsAdditive() ? *DecalAdditivePipeline : *DecalPipeline;
							Header.Pipeline.Shader = FRenderResourceManager::ResolveShader(Header.Pipeline.Shader, Header.VertexFactory->GetType());
							Header.Textures = { { Decal->GetDecalTexture(), EShaderBindFlagBits::Pixel } };
							ReceiverItems += Header.Items.Num();
							DecalBatches.Add(std::move(Header));
						}

						{
							SCOPE_CYCLE_COUNTER(STAT_DecalDraw);
							Renderer->DrawMeshes(DecalBatches);
						}
						RenderData.RenderStats.DecalDrawCalls += ReceiverItems;

						for (uint32 Index = 0; Index < static_cast<uint32>(TouchedBatches.Num()); ++Index) {
							FMeshDrawBatch& Header = DecalHeaders[TouchedBatches[Index]];
							Header = std::move(DecalBatches[Index]);
							Header.Items.Reset();
						}
						
					} }))
				return false;
		}
	}

	if (OutlineMask)
	{
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("MaterialOutline", FinalColor);
		Pass.ReadTextures = {OutlineMask, Depth};
		if (!Graph.AddRasterPass(std::move(Pass), [this, OutlinePipeline]
		                         {
				if (!bCorePassSucceeded) return;
				RenderCommand::BindPipelineState(*OutlinePipeline);
				RenderCommand::BindVertexBuffer(nullptr);
				RenderCommand::Draw(3); }))
			return false;
	}

	if (!PortalWindows.IsEmpty())
	{
		const FPipelineState* Pipeline = FRenderResourceManager::GetPSO(EPSOType::PortalWindow);
		if (Pipeline && Pipeline->Shader)
		{
			for (const FPortalWindowDraw& Window : PortalWindows)
			{
				if (Window.Style == EPortalWindowStyle::Destination && !Window.Color)
					continue;
				FRenderGraphRasterPassDesc Pass = MakeViewportPass("PortalWindow", FinalColor, Depth);
				if (Window.Color)
					Pass.ReadTextures = {Graph.ImportTexture(Window.Color, "PortalCaptureHDR")};
				if (!Graph.AddRasterPass(std::move(Pass), [this, Renderer, Pipeline, Window]
				                         {
					                         if (bCorePassSucceeded)
							                         Renderer->DrawPortalWindow(*Pipeline, Window.LocalToClip, Window.Expansion, Window.Radius,
							                             Window.Style, Window.Color != nullptr, Window.bGrayscaleDestination, Window.WindowCuts);
				                         }))
					return false;
			}
		}
	}

	// World effects share HDR before depth of field, exposure and tone mapping.
	bHasFog = false;
	if (!Options.ShowFlags.VisualizeWorldNormal && Options.ShowFlags.StaticMeshes && Options.ShowFlags.Fog && Callbacks.HeightFog)
	{
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("HeightFog", FinalColor);
		Pass.ReadTextures = {Depth};
		if (!Graph.AddRasterPass(std::move(Pass), [this, DrawFog = Callbacks.HeightFog]
		                         { bHasFog = DrawFog(); }))
			return false;

		if (std::any_of(ForwardBatches.begin(), ForwardBatches.end(),
		                [](const FMeshDrawBatch& Batch) { return Batch.bIgnoreHeightFog; }))
		{
			if (!Graph.AddRasterPass(MakeViewportPass("PhotoBackdropPostFog", FinalColor, Depth),
			                         [this, Renderer]
			                         {
				                         if (!bHasFog)
					                         return;
				                         TArray<FMeshDrawBatch> PostFogBatches;
				                         for (const FMeshDrawBatch& Batch : ForwardBatches)
				                         {
					                         if (!Batch.bIgnoreHeightFog)
						                         continue;
					                         FMeshDrawBatch Copy = Batch;
					                         Copy.Pipeline.DepthStencilState = EDepthStencilState::PrepassReadOnly;
					                         PostFogBatches.Add(std::move(Copy));
				                         }
				                         if (!PostFogBatches.IsEmpty())
					                         Renderer->DrawMeshes(PostFogBatches);
			                         }))
				return false;
		}
	}

	if (!Options.ShowFlags.VisualizeWorldNormal && Options.ShowFlags.StaticMeshes)
	{
		if (!Graph.AddRasterPass(MakeViewportPass("Translucent", FinalColor, Depth),
		                         [this, Renderer, GetFog = Callbacks.TranslucentFogConstants]
		                         {
			                         RenderTranslucent(Renderer, GetFog ? GetFog(bHasFog) : nullptr);
		                         }))
			return false;
	}

	if (!Options.ShowFlags.VisualizeWorldNormal && Callbacks.SceneText &&
	    !Graph.AddRasterPass(MakeViewportPass("SceneText", FinalColor, Depth), Callbacks.SceneText))
		return false;

	// 원판에서 샘플링할 선형 HDR 결과를 남긴다.
	if (bPortalCapture)
		return true;

	if (Options.ShowFlags.StaticMeshes && Options.ShowFlags.DepthOfField && View.FinalPostProcessSettings.HasDOFEffect())
	{
		FDOFRenderer* DOF = Renderer->GetDOF();

		if (DOF->Prepare(View, Width, Height))
		{
			const FRenderGraphTextureRef Foreground = Graph.ImportTexture(DOF->GetForegroundOutput(), "DOF_Foreground");
			const FRenderGraphTextureRef Background = Graph.ImportTexture(DOF->GetBackgroundOutput(), "DOF_Background");

			FRenderGraphTextureRef ScratchColor = Graph.CreateTexture(HDRDesc, "DOF_HDR");

			auto ForegroundPassHandler = [DOF, &Graph, FinalColor, Depth]()
			{
				DOF->OnRenderForeground(*Graph.Resolve(FinalColor), *Graph.Resolve(Depth));
			};

			if (!Graph.AddRasterPass(MakeViewportPass("DOF_Foreground", Foreground), ForegroundPassHandler))
			{
				return false;
			}

			auto BackgroundPassHandler = [DOF, &Graph, FinalColor, Depth]()
			{
				DOF->OnRenderBackground(*Graph.Resolve(FinalColor), *Graph.Resolve(Depth));
			};

			if (!Graph.AddRasterPass(MakeViewportPass("DOF_Background", Background), BackgroundPassHandler))
			{
				return false;
			}

			auto FinalizePassHandler = [DOF, &Graph, FinalColor, Depth]()
			{
				DOF->OnRenderFinalize(*Graph.Resolve(FinalColor), *Graph.Resolve(Depth));
			};

			if (!Graph.AddRasterPass(MakeViewportPass("DOF_Finalize", ScratchColor), FinalizePassHandler))
			{
				return false;
			}

			std::swap(FinalColor, ScratchColor);
		}
	}

	// 노출을 곱하기 전 HDR 값이어야 Threshold가 "정말 밝은 것"만 고르므로 렌즈 플레어는 톤맵 앞에 둔다
	if (Options.ShowFlags.LensFlares && View.FinalPostProcessSettings.LensFlareIntensity > 0.0f &&
	    !Options.ShowFlags.VisualizeSceneDepth && !Options.ShowFlags.VisualizeWorldNormal && Renderer->GetLensFlare())
	{
		const uint32 HalfWidth = std::max(Width / 2, 1u);
		const uint32 HalfHeight = std::max(Height / 2, 1u);
		const FRenderGraphTextureRef Bright = Graph.CreateTexture({HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float}, "LensFlareBright");
		const FRenderGraphTextureRef Ghost = Graph.CreateTexture({HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float}, "LensFlareGhost");
		const FRenderGraphTextureRef BlurTemp = Graph.CreateTexture({HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float}, "LensFlareBlurTemp");
		const FRenderGraphTextureRef Blurred = Graph.CreateTexture({HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float}, "LensFlareBlurred");
		const FRenderGraphTextureRef Shaped = Graph.CreateTexture({HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float}, "LensFlareBokeh");
		if (!Bright || !Shaped || !Ghost || !BlurTemp || !Blurred)
			return false;

		FRenderGraphRasterPassDesc BrightPass{};
		BrightPass.Name = "LensFlareBright";
		BrightPass.ReadTextures = {FinalColor};
		BrightPass.ColorAttachments = {{Bright, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 0.0f}}};
		if (!Graph.AddRasterPass(std::move(BrightPass), [this, Renderer, &Graph, FinalColor]
		                         { Renderer->GetLensFlare()->RenderBrightPass(View, Graph.Resolve(FinalColor)); }))
			return false;

		// 광원 점을 먼저 조리개 모양으로 번지게 해 두면, Ghost가 배율대로 복사할 때 고스트도 같은 모양이 된다
		FRenderGraphRasterPassDesc BokehPass{};
		BokehPass.Name = "LensFlareBokeh";
		BokehPass.ReadTextures = {Bright};
		BokehPass.ColorAttachments = {{Shaped, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 0.0f}}};
		if (!Graph.AddRasterPass(std::move(BokehPass), [this, Renderer, &Graph, Bright]
		                         { Renderer->GetLensFlare()->RenderBokeh(View, Graph.Resolve(Bright)); }))
			return false;

		FRenderGraphRasterPassDesc GhostPass{};
		GhostPass.Name = "LensFlareGhost";
		GhostPass.ReadTextures = {Shaped, Bright};
		GhostPass.ColorAttachments = {{Ghost, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 0.0f}}};
		if (!Graph.AddRasterPass(std::move(GhostPass), [this, Renderer, &Graph, Shaped, Bright]
		                         { Renderer->GetLensFlare()->RenderGhosts(View, Graph.Resolve(Shaped), Graph.Resolve(Bright)); }))
			return false;

		// 읽는 텍스처에 그대로 쓸 수 없으니 가로 결과는 Temp에, 세로 결과는 Blurred에 받는다
		FRenderGraphRasterPassDesc BlurHPass{};
		BlurHPass.Name = "LensFlareBlurH";
		BlurHPass.ReadTextures = {Ghost};
		BlurHPass.ColorAttachments = {{BlurTemp, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 0.0f}}};
		if (!Graph.AddRasterPass(std::move(BlurHPass), [Renderer, &Graph, Ghost]
		                         { Renderer->GetLensFlare()->RenderBlur(Graph.Resolve(Ghost), 1.0f, 0.0f); }))
			return false;

		FRenderGraphRasterPassDesc BlurVPass{};
		BlurVPass.Name = "LensFlareBlurV";
		BlurVPass.ReadTextures = {BlurTemp};
		BlurVPass.ColorAttachments = {{Blurred, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 0.0f}}};
		if (!Graph.AddRasterPass(std::move(BlurVPass), [Renderer, &Graph, BlurTemp]
		                         { Renderer->GetLensFlare()->RenderBlur(Graph.Resolve(BlurTemp), 0.0f, 1.0f); }))
			return false;

		// Bright 패스가 HDR을 다 읽은 뒤라 복사본 없이 그대로 위에 더해도 된다
		FRenderGraphRasterPassDesc Composite = MakeViewportPass("LensFlareComposite", FinalColor);
		Composite.ReadTextures = {Blurred};
		if (!Graph.AddRasterPass(std::move(Composite), [this, Renderer, &Graph, Blurred]
		                         { Renderer->GetLensFlare()->RenderComposite(View, Graph.Resolve(Blurred)); }))
			return false;
	}

	// 카메라가 자동 노출을 원해도 이 뷰포트가 Eye Adaptation을 껐으면 노출을 고정한다. 레벨 데이터는 건드리지 않는다
	FPostProcessSettings PP = View.FinalPostProcessSettings;
	PP.bAutoExposure = PP.bAutoExposure && Options.ShowFlags.EyeAdaptation;

	// 노출계는 노출을 곱하기 전의 장면 밝기를 재야 하므로 ToneMap 앞에 둔다. 그래서 노출을 바꿔도 측정값이 흔들리지 않는다
	// 노출 상태는 뷰마다 따로 둔다. 뷰포트가 계속 쓰는 렌더 타깃 묶음의 주소를 키로 쓴다
	const void* ExposureViewKey = &Targets;
	FExposureMeterRenderer* Meter = Renderer->GetExposureMeter();
	if (PP.NeedsExposureMeter() && Meter)
	{
		if (FTexture2D* MeterTarget = Meter->GetTarget(ExposureViewKey))
		{
			FRenderGraphRasterPassDesc Metering{};
			Metering.Name = "ExposureMeter";
			Metering.ReadTextures = {FinalColor};
			Metering.ColorAttachments = {{Graph.ImportTexture(MeterTarget, "ExposureMeterTarget"), ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 0.0f}}};
			if (!Graph.AddRasterPass(std::move(Metering), [this, Meter, ExposureViewKey, &Graph, FinalColor]
			                         {
					if (bCorePassSucceeded)
						Meter->Render(ExposureViewKey, Graph.Resolve(FinalColor)); }))
				return false;
		}
	}

	// 감마에 따라 같은 노출도 화면 밝기가 달라지므로, 노출계가 목표를 감마에 맞춰 바꾼다
	const float ExposureDisplayGamma = Options.bGammaCorrection ? std::max(Options.DisplayGamma, 0.01f) : 1.0f;
	// 측정값은 몇 프레임 전 것이라 그래프를 짜는 지금 CPU에서 적응시켜도 된다
	const float AdaptedEV100 = (PP.bAutoExposure && Meter) ? Meter->UpdateAdaptedEV100(ExposureViewKey, PP, ExposureDisplayGamma) : 0.0f;
	const float CameraExposure = PP.GetExposureScale(AdaptedEV100);

	FRenderGraphRasterPassDesc ToneMap{};
	ToneMap.Name = "ToneMap";
	ToneMap.ReadTextures = {FinalColor};
	ToneMap.ColorAttachments = {{SceneColor, ERenderGraphLoadAction::Clear, {0.0f, 0.0f, 0.0f, 1.0f}}};
	if (!Graph.AddRasterPass(std::move(ToneMap), [this, Renderer, bGamma = Options.bGammaCorrection, DisplayGamma = Options.DisplayGamma,
	                                              ExposureEV = Options.ExposureCompensation, CameraExposure]
	                         {
			if (bCorePassSucceeded)
			{
				if (FPipelineState* Pipeline = FRenderResourceManager::GetPSO(EPSOType::ToneMap);
					Pipeline && Pipeline->Shader && Pipeline->Shader->VertexShader && Pipeline->Shader->PixelShader)
				{
					FToneMapData Data{};
					Data.InvGamma = 1.0f / std::max(DisplayGamma, 0.01f);
					Data.bGammaCorretion = bGamma ? 1.0f : 0.0f;
					// 슬라이더는 스톱 단위라 배율로 바꿔 넘긴다. 에디터 보정(EV)은 카메라 노출 위에 한 번 더 얹는다 (UE Exposure Compensation)
					Data.Exposure = std::exp2(ExposureEV) * CameraExposure;
					FConstantBuffer* Constants = Renderer->GetToneMapConstants();
					RenderCommand::UpdateBufferData(Constants, &Data, sizeof(Data));

					RenderCommand::BindPipelineState(*Pipeline);
					RenderCommand::BindConstantBuffer(0, Constants, EShaderBindFlagBits::Pixel);
					RenderCommand::BindVertexBuffer(nullptr);
					RenderCommand::Draw(3);
				}
			} }))
		return false;

	return true;
}

bool FSceneRenderer::AddViewportPasses(FRenderGraphBuilder& Graph, FRenderer* Renderer,
                                       FSceneViewTargets& Targets, const FSceneRenderOptions& Options,
                                       const FScenePassCallbacks& Callbacks, bool& bPresentBackBuffer) // 뷰포트에 그려져야 되는 패스들을 옵션에 따라 정해진 순서로 Graph에 등록
{
	FSceneRenderOptions CoreOptions = Options;
	if (Options.ShowFlags.VisualizeLightCulling)
	{
		// 디버그 보기에서 현재 뷰의 실제 타일 목록을 생성한다.
		CoreOptions.LightingModel = ELightingModel::Lambert;
	}
	if (!AddCorePasses(Graph, Renderer, Targets, CoreOptions, Callbacks)) // 기본적으로 그려져야 되는 Core Pass 들
		return false;

	FRenderGraphTextureRef FinalColor = Graph.ImportTexture(Targets.GetFrontSceneColor(), "SceneColorFront");
	FRenderGraphTextureRef ScratchColor = Graph.ImportTexture(Targets.GetBackSceneColor(), "SceneColorBack");
	const FRenderGraphTextureRef Depth = Graph.ImportTexture(Targets.Depth.get(), "SceneDepth");

	if (!ScratchColor || !FinalColor || !Depth)
	{
		return false;
	}

	const FRenderGraphTextureRef BackColor = ScratchColor;

	bFXAAPassSucceeded = true;

	// 빌보드는 알파 마스크가 있는 불투명 프리미티브다. LDR 색을 유지하면서 깊이를 기록한다.
	if (!Options.ShowFlags.VisualizeWorldNormal && Options.ShowFlags.StaticMeshes)
	{
		if (!Graph.AddRasterPass(MakeViewportPass("BillboardOpaque", FinalColor, Depth),
		                         [this, Renderer]
		                         {
			                         PrepareDrawData(Renderer, RenderData);
			                         TArray<FMeshDrawBatch> Batches;
			                         FMeshPassProcessor Processor;
			                         if (Processor.Build(View, RenderData.RenderQueue, &RenderData,
			                                             EMeshPassType::BillboardOpaque, Batches))
			                         {
				                         Renderer->UploadViewMatrix(View.ViewProjectionMatrix);
				                         Renderer->DrawMeshes(Batches, &RenderData.RenderStats);
			                         }
		                         }))
			return false;
	}


	if (!Options.ShowFlags.VisualizeWorldNormal && Options.ShowFlags.VisualizeSceneDepth && Callbacks.DepthVisualization)
	{
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("SceneDepthVisualization", FinalColor);
		Pass.ReadTextures = {Depth};
		if (!Graph.AddRasterPass(std::move(Pass), Callbacks.DepthVisualization))
			return false;
	}

	if (View.PhotoFilterStyle != EMaterialRenderStyle::Default &&
		View.PhotoFilterRect.Width > 0.0f && View.PhotoFilterRect.Height > 0.0f &&
		!Options.ShowFlags.VisualizeWorldNormal && !Options.ShowFlags.VisualizeSceneDepth &&
		!Options.ShowFlags.VisualizeLightCulling && !Options.ShowFlags.VisualizeDepthOfField)
	{
		const FPipelineState* Pipeline = FRenderResourceManager::GetPSO(EPSOType::PhotoFilter);
		if (!Renderer->HasPhotoFilterConstants() || !Pipeline || !Pipeline->Shader ||
			!Pipeline->Shader->VertexShader || !Pipeline->Shader->PixelShader)
			return false;
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("PhotoFilter", ScratchColor);
		Pass.ReadTextures = {FinalColor};
		if (!Graph.AddRasterPass(std::move(Pass), [this, Renderer, Pipeline]
			{ Renderer->DrawPhotoFilter(*Pipeline, View); }))
			return false;
		std::swap(FinalColor, ScratchColor);
	}

	if (!Options.ShowFlags.VisualizeWorldNormal && !Options.ShowFlags.VisualizeSceneDepth &&
	    View.NeedsCameraOverlay(Options.ShowFlags.Vignette, Options.ShowFlags.CameraOverlay))
	{
		if (!Graph.AddRasterPass(MakeViewportPass("CameraOverlay", FinalColor),
		                         [this, Renderer, &Targets, bVignette = Options.ShowFlags.Vignette, bOverlay = Options.ShowFlags.CameraOverlay]
		                         {
									 if (FCameraOverlayRenderer* Overlay = Renderer->GetCameraOverlay())
									 {
				                         Overlay->OnRender(View, Targets.Width, Targets.Height, bVignette, bOverlay);
									 }
		                         }))
			return false;
	}

	if (FFXAARenderer* FXAA = Renderer->GetFXAA();
	    FXAA && Options.ShowFlags.AntiAliasing && !Options.ShowFlags.VisualizeWorldNormal && !Options.ShowFlags.VisualizeSceneDepth)
	{
		const FRenderGraphTextureRef FXAAInput = FinalColor;
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("FXAA", ScratchColor);
		if (!Graph.AddRasterPass(std::move(Pass), [this, FXAA, &Graph, FXAAInput]
		                         { bFXAAPassSucceeded = FXAA->OnRender(Graph.Resolve(FXAAInput)); }))
			return false;

		std::swap(FinalColor, ScratchColor);
	}

	if (Options.ShowFlags.VisualizeLightCulling && Options.ShowFlags.StaticMeshes && !Options.ShowFlags.VisualizeWorldNormal)
	{
		FRenderGraphRasterPassDesc Debug = MakeViewportPass("LightCullingDebug", FinalColor);
		Debug.ReadTextures = { Depth };
		if (!Graph.AddRasterPass(std::move(Debug), [this, Renderer, &Graph, Depth]
		                         {
				if (!bCorePassSucceeded) return;
				FPipelineState* Pipeline = FRenderResourceManager::GetPSO(EPSOType::LightCullingDebug);
				if (!Pipeline || !Pipeline->Shader || !Pipeline->Shader->VertexShader || !Pipeline->Shader->PixelShader)
				{
					bCorePassSucceeded = false;
					return;
				}
				FForwardLightTileGrid& Tiles = RenderData.ViewLightResources.GetTiles();
				Tiles.PreparePixelShader(Renderer, bTilesBuilt);
				RenderCommand::BindConstantBuffer(3, Tiles.GetPixelConstants(), EShaderBindFlagBits::Pixel);
				RenderCommand::BindShaderResource(9, Tiles.GetPixelResources()[0], EShaderBindFlagBits::Pixel);
				RenderCommand::BindPipelineState(*Pipeline);
				RenderCommand::BindVertexBuffer(nullptr);
				RenderCommand::Draw(3);
				RenderCommand::UnbindShaderResources(9, 1, EShaderBindFlagBits::Pixel);
				RenderCommand::BindConstantBuffer(3, nullptr, EShaderBindFlagBits::Pixel);
				Tiles.ResetPixelState(); }))
			return false;
	}

	if (Options.ShowFlags.VisualizeDepthOfField && !Options.ShowFlags.VisualizeWorldNormal && View.FinalPostProcessSettings.HasDOFEffect()) {
  auto Pass = MakeViewportPass("DOFVisualize", FinalColor);
  Pass.ReadTextures = {Depth};
  if (!Graph.AddRasterPass(std::move(Pass), [this, Renderer, &Graph, Depth] {
    Renderer->GetDOF()->OnRenderVisualize(View, *Graph.Resolve(Depth));
  })) return false;
 }
	const FSceneOverlayCallbacks& Overlay = Callbacks.Overlays;
	if (Options.ShowFlags.VisualizeCascades && Callbacks.CascadeVisualization)
	{
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("CascadeFloorVisualization", FinalColor);
		Pass.ReadTextures = {Depth};
		if (!Graph.AddRasterPass(std::move(Pass), Callbacks.CascadeVisualization))
			return false;
	}

	if (Options.ShowFlags.LandscapeLODColor && Options.ShowFlags.StaticMeshes &&
	    !Options.ShowFlags.VisualizeWorldNormal && !Options.ShowFlags.VisualizeSceneDepth)
	{
		if (!AddOverlayPass(Graph, "LandscapeLODOverlay", FinalColor, Depth, [this, Renderer]
		{
			if (!bCorePassSucceeded) return;
			FMeshPassProcessor Processor;
			TArray<FMeshDrawBatch> Batches;
			bCorePassSucceeded = Processor.Build(View, RenderData.RenderQueue, &RenderData,
			                                    EMeshPassType::LandscapeLODOverlay, Batches);
			if (bCorePassSucceeded)
				Renderer->DrawMeshes(Batches);
		}))
			return false;
	}

	if (!AddOverlayPass(Graph, "EditorSurface", FinalColor, Depth, Overlay.EditorSurface) ||
	    !AddOverlayPass(Graph, "EditorLines", FinalColor, Depth, Overlay.EditorLines) ||
	    !AddOverlayPass(Graph, "EditorGrid", FinalColor, Depth, Overlay.EditorGrid) ||
	    !AddOverlayPass(Graph, "EditorOutline", FinalColor, Depth, Overlay.EditorOutline) ||
	    !AddOverlayPass(Graph, "EditorGizmo", FinalColor, Depth, Overlay.EditorGizmo, ERenderGraphLoadAction::Clear))
		return false;

	if (Overlay.bClearEditorDepth)
	{
		FRenderGraphRasterPassDesc ClearDepth{};
		ClearDepth.Name = "EditorClearDepth";
		ClearDepth.DepthAttachment = {Depth, ERenderGraphLoadAction::Clear, 1.0f, 0};
		if (!Graph.AddRasterPass(std::move(ClearDepth), [] {}))
			return false;
	}

	if (!AddOverlayPass(Graph, "EditorUUID", FinalColor, Depth, Overlay.EditorUUID))
		return false;

	if (Overlay.BeforeGameUI && !Graph.AddRasterPass(MakeViewportPass("SceneCapture", FinalColor),
        [&Graph, FinalColor, Capture = Overlay.BeforeGameUI] { Capture(Graph.Resolve(FinalColor)); }))
        return false;

	if (View.bGameView && Callbacks.RewindVisual.Strength > 0.0f && Renderer->HasRewindVhsConstants())
	{
		const FPipelineState* Pipeline = FRenderResourceManager::GetPSO(EPSOType::RewindVhs);
		if (Pipeline && Pipeline->Shader && Pipeline->Shader->VertexShader && Pipeline->Shader->PixelShader)
		{
			const FRenderGraphTextureRef Source = FinalColor;
			const FRewindVisualParams RewindVisual = Callbacks.RewindVisual;
			FRenderGraphRasterPassDesc Pass = MakeViewportPass("RewindVhs", ScratchColor);
			Pass.ReadTextures = {Source};
			if (!Graph.AddRasterPass(std::move(Pass), [Renderer, Pipeline, &Graph, Source, RewindVisual]
			{
				Renderer->DrawRewindVhs(*Pipeline, *Graph.Resolve(Source), RewindVisual.Strength, RewindVisual.TimeSeconds, RewindVisual.BandPhase);
			}))
				return false;
			std::swap(FinalColor, ScratchColor);
		}
	}

	if (!AddOverlayPass(Graph, "GameUI", FinalColor, Depth, Overlay.GameUI))
		return false;

	bPresentBackBuffer = FinalColor == BackColor;

	return true;
}

bool FSceneRenderer::Render(FRenderer* Renderer, FSceneViewTargets& Targets, const FSceneRenderOptions& Options, const std::function<void(FScenePassCallbacks&)>& ExtraPasses)
{
	FTexture2D* ColorTarget = Targets.GetFrontSceneColor();
	FTexture2D* DepthTarget = Targets.Depth.get();
	if (!World || !Renderer || !ColorTarget || !DepthTarget)
		return false;
	const uint32 Width = ColorTarget->GetWidth();
	const uint32 Height = ColorTarget->GetHeight();
	if (!Width || !Height || !Targets.IsValidFor(Width, Height))
		return false;

	FScenePassCallbacks Callbacks;
	Callbacks.HeightFog = [this, Renderer, DepthTarget, ColorTarget]
	{
		return RenderHeightFog(Renderer, DepthTarget, ColorTarget);
	};
	Callbacks.TranslucentFogConstants = [Renderer](bool bHasFog)
	{
		FHeightFogRenderer* Fog = Renderer->GetHeightFog();
		return Fog ? Fog->GetTranslucentFogConstants(bHasFog) : nullptr;
	};
	Callbacks.SceneText = [this, Renderer]
	{
		RenderSceneText(Renderer);
	};

	if (ExtraPasses)
		ExtraPasses(Callbacks);

	FRenderGraphBuilder Graph;
	if (bPortalCapture)
		return AddCorePasses(Graph, Renderer, Targets, Options, Callbacks) && Graph.Execute() && DidCorePassSucceed();

	bool bPresentBackBuffer = false;
	if (!AddViewportPasses(Graph, Renderer, Targets, Options, Callbacks, bPresentBackBuffer) || !Graph.Execute() || !DidCorePassSucceed() || !DidFXAAPassSucceed())
	{
		return false;
	}

	if (bPresentBackBuffer)
		Targets.SwapSceneColor();

	return true;
}

// 반투명 렌더링
void FSceneRenderer::RenderTranslucent(FRenderer* Renderer, FConstantBuffer* FogConstants)
{
	if (!Renderer)
	{
		return;
	}

	RenderCommand::BindConstantBuffer(3, FogConstants, EShaderBindFlagBits::Pixel);
	PrepareDrawData(Renderer, RenderData);
	TArray<FMeshDrawBatch> Batches;
	FMeshPassProcessor Processor;
	if (Processor.Build(View, RenderData.RenderQueue, &RenderData,
	                    EMeshPassType::Translucent, Batches))
	{
		Renderer->UploadViewMatrix(View.ViewProjectionMatrix);
		Renderer->DrawMeshes(Batches, &RenderData.RenderStats);
	}
	RenderCommand::BindConstantBuffer(3, nullptr, EShaderBindFlagBits::Pixel);
}

void FSceneRenderer::GatherRenderPackets(FScene& Scene, FSceneRenderData& Data,
                                         const FViewContext& InputView, const FFrustumPlanes* Frustum, FRenderer* Renderer) // 여기서 꼭 renderer를 매개변수로 받아야 할까?
{
	FViewContext View = InputView;
	if (!View.LandscapeLODs)
		View.LandscapeLODs = PrepareLandscapeLODs(Scene, View, Data);
	Data.ResetFrame();
	FRenderQueue& RenderQueue = Data.RenderQueue;
	FRenderStats& RenderStats = Data.RenderStats;
	auto& VisibleProxies = Data.VisibleProxies;
	RenderStats.bLandscapeFrustumCulling = Frustum && GLandscapeFrustumCulling;
	auto& GatherChunks = Data.GatherChunks;
	using FGatherChunk = FSceneRenderData::FGatherChunk;

	{
		SCOPE_CYCLE_COUNTER(STAT_FrustumCull);
		// 표시 상태는 프록시 캐시로 판정해 오클루전과 드로우 수집 전에 제외한다.
		const auto Visit = [&](FPrimitiveSceneProxy* Proxy)
		{
			// Disabled Landscape culling is handled by the full-scene loop below.
			if (!GLandscapeFrustumCulling && GetLandscapeProxy(Proxy))
				return;
			if (!Proxy->IsShown(View.bGameView))
				return;
			const UPrimitiveComponent* Component = Proxy->GetComponent();
			if (Component && Component->bFirstPersonOnly &&
				(!View.FirstPersonPropOwner || Component->GetOwner() != View.FirstPersonPropOwner))
				return;
			VisibleProxies.Add(Proxy);
		};

		if (Frustum)
		{
			Scene.BVH.QueryCull(
			    FrustumAllPlanesMask,
			    [Frustum](const FBox& Bounds, uint32& Mask)
			    {
				    return static_cast<EBVHCullResult>(ClassifyBoxInFrustum(Bounds, *Frustum, Mask));
			    },
			    Visit);
		}
		else
		{
			Scene.BVH.QueryCull(0, [](const FBox&, uint32&)
			                    { return EBVHCullResult::Inside; }, Visit);
		}
	}

	for (FPrimitiveSceneProxy* Proxy : Scene.PrimitiveSceneProxies)
	{
		const auto* Landscape = GetLandscapeProxy(Proxy);
		if (!Landscape || !Landscape->IsReadyToRender() || !Proxy->IsShown(View.bGameView))
			continue;
		++RenderStats.LandscapeTotalChunks;
		if (!GLandscapeFrustumCulling)
			VisibleProxies.Add(Proxy);
	}
	for (const FPrimitiveSceneProxy* Proxy : VisibleProxies)
	{
		const auto* Landscape = GetLandscapeProxy(Proxy);
		if (Landscape && Landscape->IsReadyToRender())
			++RenderStats.LandscapeVisibleChunks;
	}

	RenderStats.TotalPrimitives = Scene.PrimitiveSceneProxies.Num();

	RenderStats.VisiblePrimitives = VisibleProxies.Num();

	constexpr uint32 ExtraSlots = 4096;
	const uint32 VisibleCount = VisibleProxies.Num();
	const uint32 MaxSlots = VisibleCount + ExtraSlots;
	if (Renderer)
		Data.ObjectConstants.SetNum(MaxSlots);
	const bool bPrepareObjectSlots = Renderer != nullptr;
	uint32 NextExtraSlot = VisibleCount;

	// 조각 수 = 스레드 수 × 4. 잘게 나눠야 먼저 끝난 스레드가 남은 조각을 가져가서 부하가 고르게 된다.
	const uint32 NumThreads = Tasks::FTaskScheduler::Get().GetNumWorkers() + 1;
	const uint32 ChunkCount = FMath::Clamp(VisibleCount, 1u, NumThreads * 4);

	if (static_cast<uint32>(GatherChunks.Num()) < ChunkCount)
		GatherChunks.SetNum(ChunkCount); // 늘릴 때만. 줄이지 않아야 배열 용량이 계속 재사용된다.

	// Renderer가 있으면 불투명 스태틱 메시는 패킷 대신 조각별 묶음에 작은 항목으로 넣는다.
	// 동일 바인딩의 개별 드로우를 묶어 패킷 복사와 항목별 정렬을 줄인다.
	const bool bStaticGroups = Renderer != nullptr;

	{
		SCOPE_CYCLE_COUNTER(STAT_GatherElements);

		Tasks::ParallelForChunks(VisibleCount, ChunkCount, [&](uint32 Begin, uint32 End, uint32 ChunkIndex)
		                         {
				FGatherChunk& Out = GatherChunks[ChunkIndex];      // 이 조각 전용. 다른 스레드는 절대 안 건드림
				// (머티리얼, 메시) 묶음 찾기. 조합이 몇 개뿐이라 선형 탐색이면 충분하고, 바로 전 묶음을 먼저 본다.
				const auto FindGroup = [&Out](UMaterial* Material, UStaticMesh* Mesh) -> FStaticDrawGroup&
					{
						if (Out.LastGroup < Out.Groups.size())
						{
							FStaticDrawGroup& Last = Out.Groups[Out.LastGroup];
							if (Last.Material == Material && Last.Mesh == Mesh)
								return Last;
						}
						for (uint32 g = 0; g < Out.Groups.size(); ++g)
						{
							FStaticDrawGroup& Group = Out.Groups[g];
							if (Group.Material == Material && Group.Mesh == Mesh)
							{
								Out.LastGroup = g;
								return Group;
							}
						}
						Out.LastGroup = static_cast<uint32>(Out.Groups.size());
						FStaticDrawGroup& Group = Out.Groups.emplace_back();
						Group.Material = Material;
						Group.Mesh = Mesh;
						return Group;
					};

				for (uint32 VisibleIndex = Begin; VisibleIndex < End; ++VisibleIndex)
				{
					FPrimitiveSceneProxy* Proxy = VisibleProxies[VisibleIndex];   // 읽기만
					if (!Proxy->IsVisible()) continue;

					UStaticMesh* Mesh = Proxy->GetMesh();
					if (!Mesh)
					{
						Out.SlowPathIndices.Add(VisibleIndex);     // 컴포넌트를 건드리는 경로는 메인이 나중에
						continue;
					}

					const FMeshRenderState& MeshState = *Proxy->GetRenderState();

					uint32 Slot = InvalidObjectSlot;
					if (bPrepareObjectSlots)
					{
						// 칸 VisibleIndex는 이 반복만 쓴다 → 스레드끼리 겹치지 않음
						const FPerObjectConstants Constants =
							MakePerObjectConstants(Proxy->GetLocalToWorld(), Proxy->bReceiveShadow);

						Data.ObjectConstants[VisibleIndex] = Constants;

						Slot = VisibleIndex;
					}

					const bool bPhotoStyleOverride = Proxy->GetPhotoRenderStyle() != EMaterialRenderStyle::Default;
					for (int32 i = 0; i < MeshState.Sections.Num(); ++i)
					{
						const FCachedMeshSection& Section = Proxy->GetSection(i);
						Out.Triangles += Section.IndexCount / 3;

						if (bStaticGroups && !bPhotoStyleOverride && Section.Material &&
						    Section.Material->IsOpaqueOrMasked() && Section.Material->PSOType != EPSOType::Billboard)
						{
							FStaticDrawGroup& Group = FindGroup(Section.Material, Mesh);
							Group.Items.push_back({ Proxy, Slot, Section.StartIndex, Section.IndexCount });
							++Out.StaticDrawCount;
							continue;
						}

						FRenderPacket& Packet = Out.Packets.AddDefaulted_GetRef();   // 조각 전용 배열에 추가
						Packet.Proxy = Proxy;
						Packet.Mesh = Mesh;
						Packet.Material = Section.Material;
						Packet.StartIndex = Section.StartIndex;
						Packet.IndexCount = Section.IndexCount;
						Packet.Slot = Slot;
						if (Section.Material && Section.Material->IsTranslucent())
						{
							// 반투명 메시도 먼 것부터 그리도록 카메라 거리를 정렬 키에 싣는다
							const FVector Delta = Proxy->GetBounds().Center - View.CameraPosition;
							Packet.CameraToParticleDistance = Delta.Dot(Delta);
						}
					}
				} });

		// 이 뷰의 스태틱 드로우 수를 세고, 실제 렌더링할 때에만 해당 묶음을 바인딩한다.
		uint32 StaticDraws = 0;
		if (Renderer)
		{
			for (uint32 c = 0; c < ChunkCount; ++c)
			{
				StaticDraws += GatherChunks[c].StaticDrawCount;
			}
		}

		uint32 TotalPackets = 0;
		for (uint32 c = 0; c < ChunkCount; ++c)
			TotalPackets += GatherChunks[c].Packets.Num();

		RenderQueue.Reserve(TotalPackets + 256); // 느린 경로 몫 약간 여유
		for (uint32 c = 0; c < ChunkCount; ++c)
			if (GatherChunks[c].Packets.Num() > 0)
				RenderQueue.Append(GatherChunks[c].Packets); // 조각 순서대로 이어 붙이기

		for (uint32 c = 0; c < ChunkCount; ++c)
		{
			for (uint32 VisibleIndex : GatherChunks[c].SlowPathIndices)
			{
				FPrimitiveSceneProxy* Proxy = VisibleProxies[VisibleIndex];
				UPrimitiveComponent* Primitive = Proxy->GetComponent();
				if (!Primitive || !Primitive->IsVisible())
					continue;

				if (Proxy->GetProxyType() == FPrimitiveSceneProxy::EPT_SkeletalMesh && !View.bShowSkeletalMesh)
					continue;

				const int32 FirstNew = RenderQueue.Num();

				Proxy->GetDynamicMeshElements(RenderQueue, View);

				// 반투명 스킨드 메시 등은 거리를 채우지 않으므로 프록시 중심까지의 거리로 먼 것부터 그리게 한다.
				// 파티클처럼 패킷이 이미 거리를 넣었으면 그대로 둔다.
				for (int32 p = FirstNew; p < RenderQueue.Num(); ++p)
				{
					FRenderPacket& Packet = RenderQueue[p];
					if (Packet.Material && Packet.Material->IsTranslucent() && Packet.CameraToParticleDistance == 0.0f)
					{
						const FVector Delta = Proxy->GetBounds().Center - View.CameraPosition;
						Packet.CameraToParticleDistance = Delta.Dot(Delta);
					}
				}

				// continue 없이 항상 여기까지 와서 새 패킷에 여유 칸을 배정한다.
				for (int32 p = FirstNew; p < RenderQueue.Num(); ++p)
				{
					if (!bPrepareObjectSlots || NextExtraSlot >= MaxSlots)
						break;
					FRenderPacket& Packet = RenderQueue[p];
					const FMatrix& Model = Packet.Proxy ? Packet.Proxy->GetLocalToWorld() : Packet.Model ? *Packet.Model
					                                                                                     : FMatrix::Identity;
					Data.ObjectConstants[NextExtraSlot] = MakePerObjectConstants(Model);
					Packet.Slot = NextExtraSlot++;
				}
			}
		}

		for (uint32 c = 0; c < ChunkCount; ++c)
			RenderStats.Triangles += GatherChunks[c].Triangles;

		if (bPrepareObjectSlots)
			Data.ObjectConstants.SetNum(NextExtraSlot);
		RenderStats.DrawCalls = RenderQueue.Num() + StaticDraws;
	}
}

void FSceneRenderer::PrepareDrawData(FRenderer* Renderer, const FSceneRenderData& Data)
{
	if (!Renderer)
		return;
	if (uint8* Destination = Renderer->BeginObjectConstants(static_cast<uint32>(Data.ObjectConstants.Num())))
	{
		for (int32 Index = 0; Index < Data.ObjectConstants.Num(); ++Index)
			std::memcpy(Destination + static_cast<size_t>(Index) * ObjectSlotBytes,
			            &Data.ObjectConstants[Index], sizeof(FPerObjectConstants));
		Renderer->EndObjectConstants();
	}
}

bool FSceneRenderer::CompareDecalSortOrder(const UDecalComponent* A, const UDecalComponent* B)
{
	return A->GetSortOrder() < B->GetSortOrder();
}

// 콘솔 명령 (UE처럼 기능을 가진 런타임 코드에 둔다. 에디터 출력 로그와 게임이 같은 명령을 쓴다)
namespace
{
	FAutoConsoleCommand GCSMCommand(
	    "CSM", "CSM Count <1-4> | CSM LogRatio <0.0-1.0>", "Cascaded shadow map settings",
	    [](const TArray<FString>& Args, const FString&)
	    {
			if (Args.Num() != 3) return false;
			if (ConsoleUtils::EqualsIgnoreCase(Args[1], "COUNT"))
			{
				uint32 Count = 0;
				if (!ConsoleUtils::ParseNumber(Args[2], Count) || !FSceneRenderer::SetCascadeCount(Count)) return false;
				FLog::Log(ELogVerbosity::Info, "CSM Count: {}", Count);
				return true;
			}
			if (ConsoleUtils::EqualsIgnoreCase(Args[1], "LOGRATIO"))
			{
				float Ratio = 0.0f;
				if (!ConsoleUtils::ParseNumber(Args[2], Ratio) || !FSceneRenderer::SetCascadeLogRatio(Ratio)) return false;
				FLog::Log(ELogVerbosity::Info, "CSM LogRatio: {}", Ratio);
				return true;
			}
			return false; });
}
