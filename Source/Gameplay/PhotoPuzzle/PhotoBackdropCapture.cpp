#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoBackdropCapture.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"

#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Actor/PortalActor.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCameraMath.h"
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
#include "Render/ShadowRendering.h"
#include "Render/Texture2D.h"

#include <d3d11.h>
#include <algorithm>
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
} // namespace

bool ShouldHidePortalInBackdrop(const APortalActor& Portal, const FFrustumPlanes& Volume)
{
	const UWorld* World = Portal.GetWorld();
	if (!Portal.GetRootComponent() || (World && World->IsPendingDestroy(&Portal)) || !PhotoProtection::CanCapture(&Portal))
		return false;

	const bool bPointInside = PhotoCaptureCameraMath::IsPointInsideVolume(Volume, Portal.GetActorLocation(), 40.0f);
	const bool bMeshIntersects = PhotoCaptureCameraMath::VolumeMayIntersectActorMeshes(Volume, Portal, false);
	return (bPointInside || bMeshIntersects) && HasAnyShownPrimitive(Portal);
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
	const FSceneRenderOptions* BaseRenderOptions)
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
			OffscreenView.FirstPersonPropOwner = nullptr;
			OffscreenView.ViewIndex = 0;
			OffscreenView.bGameView = true;
			OffscreenView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(RenderW), static_cast<float>(RenderH)};
			OffscreenView.PhotoFilterRect = CropFrame.ToRect();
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

			UTexture2D* BackdropRaw = FPhotoCapture::CreateCroppedTexture(TempTargets.GetFrontSceneColor(), CropFrame);
			return TSharedPtr<UTexture2D>(BackdropRaw);
		});
}
} // namespace PhotoBackdropCapture

namespace PhotoLightingCapture
{
namespace
{
// 사진 볼륨의 꼭짓점을 광원 공간으로 옮겨 그림자 투영 범위를 구한다.
FBox GetReceiverLightBounds(const FFrustumPlanes& Volume, const FMatrix& WorldToLight)
{
	FBox Bounds{FVector(FLT_MAX, FLT_MAX, FLT_MAX), FVector(-FLT_MAX, -FLT_MAX, -FLT_MAX)};
	for (int32 X = 0; X < 2; ++X)
		for (int32 Y = 2; Y < 4; ++Y)
			for (int32 Z = 4; Z < 6; ++Z)
			{
				const FPlane& A = Volume.Planes[X];
				const FPlane& B = Volume.Planes[Y];
				const FPlane& C = Volume.Planes[Z];
				const FVector BC = FVector::Cross(B.Normal, C.Normal);
				const float Denominator = FVector::Dot(A.Normal, BC);
				if (std::abs(Denominator) <= SMALL_NUMBER)
					continue;
				const FVector Corner = (BC * -A.Distance +
					FVector::Cross(C.Normal, A.Normal) * -B.Distance +
					FVector::Cross(A.Normal, B.Normal) * -C.Distance) / Denominator;
				const FVector P = WorldToLight.TransformPosition(Corner);
				Bounds.Expand({P, P});
			}
	return Bounds;
}

// 고정 카메라 에셋에 저장할 깊이를 GPU에서 읽고 16비트로 변환한다.
void ReadBakedShadow(FRenderDevice& Device, FTexture2D& Depth, D3D11_TEXTURE2D_DESC Desc, TArray<uint16>& Out)
{
	Desc.Usage = D3D11_USAGE_STAGING;
	Desc.BindFlags = 0;
	Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> Staging;
	if (FAILED(Device.GetDevice()->CreateTexture2D(&Desc, nullptr, Staging.GetAddressOf())))
		return;

	ID3D11DeviceContext* Context = Device.GetContext();
	Context->CopyResource(Staging.Get(), Depth.GetRawPtr());
	D3D11_MAPPED_SUBRESOURCE Mapped{};
	if (FAILED(Context->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped)))
		return;

	Out.SetNum(static_cast<int32>(Desc.Width * Desc.Height));
	for (uint32 Y = 0; Y < Desc.Height; ++Y)
	{
		const auto* Row = reinterpret_cast<const uint32*>(static_cast<const uint8*>(Mapped.pData) + Y * Mapped.RowPitch);
		for (uint32 X = 0; X < Desc.Width; ++X)
			Out[Y * Desc.Width + X] = static_cast<uint16>((Row[X] & 0x00ffffffu) >> 8);
	}
	Context->Unmap(Staging.Get(), 0);
}
}

// 사진 기준 주광원과 주변광을 저장하고, 주광원의 정적 그림자를 한 장 렌더링한다.
FFrozenPhotoLightData Capture(UWorld& World, const FMatrix& PhotoToWorld,
	const FFrustumPlanes& WorldVolume, bool bBakeForAsset)
{
	FFrozenPhotoLightData Out;
	Out.bEnabled = true;
	const FScene& Scene = World.GetScene();
	Out.AmbientColorIntensity = Scene.GetAmbientLight(true).ColorIntensity;
	const FDirectionalLightSceneProxy* MainLight = nullptr;
	FVector Direction;
	for (const FDirectionalLightSceneProxy* Light : Scene.GetDirectionalLights())
	{
		if (!Light || !Light->IsEnabled() || !Light->IsShown(true))
			continue;
		FLightRenderParameters Params{};
		Light->GetLightShaderParameters(Params);
		if (Params.Intensity <= Out.DirectionalIntensity)
			continue;
		MainLight = Light;
		Direction = Params.Direction.GetSafeNormal();
		Out.DirectionalIntensity = Params.Intensity;
		Out.DirectionalColor = Params.Color;
	}

	if (!MainLight || Direction.SizeSquared() <= SMALL_NUMBER)
		return Out;
	Out.LocalDirectionalDirection = PhotoToWorld.Inverse().TransformVector(Direction).GetSafeNormal();
	FRenderer* Renderer = GEngine ? GEngine->GetEngineLoop().GetRenderer() : nullptr;
	FRenderDevice* Device = FRenderDevice::Get();
	if (!MainLight->CastsDynamicShadow() || !Renderer || !Device || !Device->GetDevice() || !Device->GetContext())
		return Out;

	const FVector Origin = PhotoToWorld.TransformPosition(FVector::ZeroVector);
	const FMatrix LightRotation = LookAt(FVector::ZeroVector, Direction, FVector(0.0f, 0.0f, 1.0f));
	const FMatrix ToCaptureOrigin = FMatrix::MakeTranslation(-Origin);
	const FMatrix WorldToLight = ToCaptureOrigin * LightRotation;
	FBox Bounds = GetReceiverLightBounds(WorldVolume, WorldToLight);
	if (Bounds.Min.X >= Bounds.Max.X || Bounds.Min.Y >= Bounds.Max.Y || Bounds.Min.Z >= Bounds.Max.Z)
		return Out;
	constexpr uint32 Size = FFrozenPhotoLightData::ShadowMapSize;
	const float TexelSize = std::max(Bounds.Max.Y - Bounds.Min.Y, Bounds.Max.Z - Bounds.Min.Z) / (Size - 4);
	const FVector Padding(1.0f, TexelSize * 2.0f, TexelSize * 2.0f);
	Bounds.Min -= Padding;
	Bounds.Max += Padding;

	TArray<FPrimitiveSceneProxy*> Casters;
	float Near = Bounds.Min.X;
	for (FPrimitiveSceneProxy* Proxy : Scene.PrimitiveSceneProxies)
	{
		if (!Proxy || !Proxy->bCastsShadow || !Proxy->IsShown(true) ||
			Proxy->GetComponent()->GetMobility() != EComponentMobility::Static)
			continue;
		const FAABB& Box = Proxy->GetBounds();
		const FBox WorldBox{Box.Center - Box.Extent, Box.Center + Box.Extent};
		const FBox Caster = WorldBox.GetWorldAABB(WorldToLight);
		if (Caster.Min.X > Bounds.Max.X ||
			Caster.Min.Y > Bounds.Max.Y || Caster.Max.Y < Bounds.Min.Y ||
			Caster.Min.Z > Bounds.Max.Z || Caster.Max.Z < Bounds.Min.Z)
			continue;
		Near = std::min(Near, Caster.Min.X - 1.0f);
		Casters.Add(Proxy);
	}

	TArray<FMeshDrawBatch> Batches;
	FMeshPassProcessor Processor;
	if (Casters.IsEmpty() || !Processor.Build(Casters, EPSOType::ShadowDepth, Batches, -Origin) || Batches.IsEmpty())
		return Out;

	D3D11_TEXTURE2D_DESC Desc{};
	Desc.Width = Desc.Height = Size;
	Desc.MipLevels = Desc.ArraySize = 1;
	Desc.Format = DXGI_FORMAT_R24G8_TYPELESS;
	Desc.SampleDesc.Count = 1;
	Desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
	auto Depth = std::make_unique<FTexture2D>(Device->GetDevice(), Desc, nullptr);
	auto PassCB = RenderCommand::CreateConstantBuffer(sizeof(FShadowDepthPassConstants));
	if (!Depth->GetDSV() || !Depth->GetSRV() || !PassCB)
		return Out;

	const FMatrix Projection = Ortho(Bounds.Min.Y, Bounds.Max.Y, Bounds.Max.Z, Bounds.Min.Z, Near, Bounds.Max.X);
	const float InverseDepthRange = 1.0f / (Bounds.Max.X - Near);
	{
		PhotoBackdropCapture::FScopedRenderTargetBackup Backup(Device->GetContext());
		RenderCommand::SetRenderTargets(0, nullptr, Depth.get());
		RenderCommand::ClearDepthStencil(Depth.get());
		RenderCommand::SetViewport(0, 0, Size, Size);
		FShadowDepthPassConstants Constants{};
		Constants.LightDirection = Direction;
		Constants.ShadowParams = FVector4(0.5f * InverseDepthRange, TexelSize * InverseDepthRange, 3.0f, InverseDepthRange);
		RenderCommand::UpdateBufferData(PassCB.get(), &Constants, sizeof(Constants));
		RenderCommand::BindConstantBuffer(3, PassCB.get(), EShaderBindFlagBits::Vertex);
		Renderer->UploadViewMatrix(LightRotation * Projection);
		Renderer->DrawMeshes(Batches);
		RenderCommand::BindConstantBuffer(3, nullptr, EShaderBindFlagBits::Vertex);
	}

	Out.PhotoToShadowClip = PhotoToWorld * ToCaptureOrigin * LightRotation * Projection;
	if (bBakeForAsset)
		ReadBakedShadow(*Device, *Depth, Desc, Out.BakedShadowDepth);
	else
		Out.ShadowMap = std::make_shared<UTexture2D>(std::move(Depth));
	return Out;
}

// 에셋의 16비트 깊이를 배치 재질이 공유하는 GPU 텍스처로 올린다.
void UploadBakedShadow(FFrozenPhotoLightData& Light)
{
	constexpr uint32 Size = FFrozenPhotoLightData::ShadowMapSize;
	FRenderDevice* Device = FRenderDevice::Get();
	if (Light.BakedShadowDepth.Num() != static_cast<int32>(Size * Size) || !Device || !Device->GetDevice())
		return;

	D3D11_TEXTURE2D_DESC Desc{};
	Desc.Width = Desc.Height = Size;
	Desc.MipLevels = Desc.ArraySize = 1;
	Desc.Format = DXGI_FORMAT_R16_UNORM;
	Desc.SampleDesc.Count = 1;
	Desc.Usage = D3D11_USAGE_IMMUTABLE;
	Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	auto Texture = std::make_unique<FTexture2D>(Device->GetDevice(), Desc, Light.BakedShadowDepth.GetData(), Size * sizeof(uint16));
	if (Texture->GetSRV())
		Light.ShadowMap = std::make_shared<UTexture2D>(std::move(Texture));
	Light.BakedShadowDepth.Empty();
}
} // namespace PhotoLightingCapture
