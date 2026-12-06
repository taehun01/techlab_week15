#include "EnginePCH.h"
#include "Render/Renderer.h"
#include "Render/GeometryGenerator.h"
#include "Render/SceneRenderData.h"
#include "Render/RenderCommand.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "Render/PostProcess/HeightFogRenderer.h"
#include "Render/PostProcess/FXAARenderer.h"
#include "Render/PostProcess/ToneMapData.h"
#include "Render/DecalData.h"

#include "Render/PostProcess/CameraOverlayRenderer.h"
#include "Text/TextRenderer.h"
#include "Render/SkyboxRenderer.h"
#include "Core/Misc/Paths.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Render/PostProcess/DOFRenderer.h"
#include "Render/PostProcess/ExposureMeterRenderer.h"
#include "Render/PostProcess/LensFlareRenderer.h"
#include "Landscape/LandscapeSplat.h"
#include "Landscape/LandscapeVertexFactory.h"

namespace
{
	constexpr uint32 PerObjectSlotConstants = 16;
	constexpr uint32 MinPerObjectSlots = 1024;

	struct alignas(16) FRewindVhsConstants
	{
		float InvWidth;
		float InvHeight;
		float Strength;
		float TimeSeconds;
		float BandPhase;
		float Padding[3];
	};
	static_assert(sizeof(FRewindVhsConstants) == 32);
	struct alignas(16) FPhotoFilterConstants
	{
		FVector4 Frame;
		uint32 Style;
		uint32 Padding[3]{};
	};
	static_assert(sizeof(FPhotoFilterConstants) == 32);

	struct FPortalWindowConstants
	{
		FMatrix LocalToClip;
		float Radius = FGeometryGenerator::PortalOpeningRadius + 0.55f; // 테두리 안쪽과 살짝 겹친다.
		uint32 SegmentCount = 64;
		float Expansion = 0.0f;
		EPortalWindowStyle Style = EPortalWindowStyle::Destination;
		float IconRadius = 0.0f;
		float DestinationBlend = 0.0f;
		uint32 GrayscaleDestination = 0;
		float CrtRollPhase = 0.0f;
		uint32 NoiseFrame = 0;
		uint32 CutCount = 0;
		float Padding[2] = {};
	};
	static_assert(sizeof(FPortalWindowConstants) == 112);

	// 화면 네 모서리를 원판 좌표로 역투영해 화면을 덮는 최소 반경을 구한다.
	float GetPortalCoveringRadius(const FMatrix& LocalToClip, float WindowRadius)
	{
		float Radius = WindowRadius;
		for (const float X : {-1.0f, 1.0f})
		{
			for (const float Y : {-1.0f, 1.0f})
			{
				const float Ax = LocalToClip[0][0] - X * LocalToClip[0][3];
				const float Bx = LocalToClip[1][0] - X * LocalToClip[1][3];
				const float Ay = LocalToClip[0][1] - Y * LocalToClip[0][3];
				const float By = LocalToClip[1][1] - Y * LocalToClip[1][3];
				const float Determinant = Ax * By - Bx * Ay;
				if (std::abs(Determinant) <= SMALL_NUMBER)
					continue;
				const float Cx = X * LocalToClip[3][3] - LocalToClip[3][0];
				const float Cy = Y * LocalToClip[3][3] - LocalToClip[3][1];
				const float U = (Cx * By - Bx * Cy) / Determinant;
				const float V = (Ax * Cy - Cx * Ay) / Determinant;
				Radius = std::max(Radius, std::hypot(U, V));
			}
		}
		return Radius * 1.01f;
	}
}

FRenderer::FRenderer() = default;
FRenderer::~FRenderer() = default;

bool FRenderer::Init()
{
	bUsePerObjectSlots = RenderCommand::SupportsConstantBufferOffsets();
	ObjectCB = RenderCommand::CreateConstantBuffer(sizeof(FForwardObjectConstants));
	ViewCB = RenderCommand::CreateConstantBuffer(sizeof(FMatrix));
	MaterialCB = RenderCommand::CreateConstantBuffer(sizeof(FForwardMaterialConstants));
	LandscapeLODCB = RenderCommand::CreateConstantBuffer(sizeof(FLandscapeLODParameters));
	if (!ObjectCB || !ViewCB || !MaterialCB || !LandscapeLODCB)
		return false;
	return true;
}

void FRenderer::UploadViewMatrix(const FMatrix& ViewProjection)
{
	RenderCommand::UpdateBufferData(ViewCB.get(), &ViewProjection, sizeof(ViewProjection));
}

// 확장 진행률을 반영한 포탈 원판 반경을 구한다.
float FRenderer::GetPortalWindowDrawRadius(const FMatrix& LocalToClip, float Expansion, float WindowRadius)
{
	return Expansion > 0.0f ? FMath::Lerp(WindowRadius, GetPortalCoveringRadius(LocalToClip, WindowRadius), Expansion) : WindowRadius;
}

// 포탈 창 셰이더가 만드는 원판을 현재 장면의 색상과 깊이 타깃에 그린다.
void FRenderer::DrawPortalWindow(const FPipelineState& Pipeline, const FMatrix& LocalToClip, float Expansion, float WindowRadius,
                                 EPortalWindowStyle Style, bool bHasDestination, bool bGrayscaleDestination,
                                 std::span<const FFrustumPlanes> WindowCuts)
{
	if (!PortalWindowConstants)
		PortalWindowConstants = RenderCommand::CreateConstantBuffer(sizeof(FPortalWindowConstants));
	if (!PortalWindowConstants)
		return;

	FPortalWindowConstants Data{LocalToClip};
	if (WindowRadius > 0.0f)
		Data.Radius = WindowRadius;
	Data.IconRadius = Data.Radius;
	Data.Style = Style;
	Data.GrayscaleDestination = bGrayscaleDestination ? 1u : 0u;
	constexpr double CrtRollPeriodSeconds = 1.0;
	const double TimeSeconds = FPlatformTime::Seconds();
	Data.CrtRollPhase = static_cast<float>(std::fmod(TimeSeconds, CrtRollPeriodSeconds) / CrtRollPeriodSeconds);
	Data.NoiseFrame = static_cast<uint32>(std::fmod(TimeSeconds * 24.0, 4096.0));
	Data.CutCount = static_cast<uint32>(WindowCuts.size());
	if (Data.CutCount > 0)
	{
		const uint32 PlaneCount = Data.CutCount * 6;
		if (!PortalWindowCutPlanes || PortalWindowCutPlanes->GetCapacity() < PlaneCount)
			PortalWindowCutPlanes = RenderCommand::CreateDynamicStructuredBuffer(PlaneCount, sizeof(FVector4));
		if (!PortalWindowCutPlanes || !PortalWindowCutPlanes->GetSRV())
			return;

		auto* Planes = static_cast<FVector4*>(RenderCommand::MapWriteDiscard(PortalWindowCutPlanes.get()));
		if (!Planes)
			return;
		for (const FFrustumPlanes& Cut : WindowCuts)
			for (const FPlane& Plane : Cut.Planes)
				*Planes++ = FVector4(Plane.Normal, Plane.Distance);
		RenderCommand::Unmap(PortalWindowCutPlanes.get());
	}
	Data.Expansion = Expansion;
	if (bHasDestination)
	{
		const float T = FMath::Clamp(Expansion / 0.24f, 0.0f, 1.0f);
		Data.DestinationBlend = T * T * (3.0f - 2.0f * T);
	}
	Data.Radius = GetPortalWindowDrawRadius(LocalToClip, Expansion, Data.Radius);
	RenderCommand::UpdateBufferData(PortalWindowConstants.get(), &Data, sizeof(Data));
	RenderCommand::BindPipelineState(Pipeline);
	RenderCommand::BindConstantBuffer(0, PortalWindowConstants.get(), EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	RenderCommand::BindSamplerState(0, ESamplerState::LinearClamp, EShaderBindFlagBits::Pixel);
	if (Data.CutCount > 0)
		RenderCommand::BindShaderResource(1, PortalWindowCutPlanes.get(), EShaderBindFlagBits::Pixel);
	RenderCommand::BindVertexBuffer(nullptr);
	RenderCommand::Draw(Data.SegmentCount * 3);
	if (Data.CutCount > 0)
		RenderCommand::UnbindShaderResources(1, 1, EShaderBindFlagBits::Pixel);
}

void FRenderer::BindBatch(const FMeshDrawBatch& Batch)
{
	RenderCommand::BindPipelineState(Batch.Pipeline);
	if (Batch.bForceWireframe)
		RenderCommand::SetRasterizerState(ERasterizerState::Wireframe);

	Batch.VertexFactory->Bind();
	if (Batch.VertexFactory->GetType() == EVertexFactoryType::Landscape)
	{
		RenderCommand::UpdateBufferData(LandscapeLODCB.get(), &Batch.LandscapeLODParams, sizeof(Batch.LandscapeLODParams));
		RenderCommand::BindConstantBuffer(LandscapeLODConstantsSlot, LandscapeLODCB.get(), EShaderBindFlagBits::Vertex);
	}

	if (Batch.LandscapeSplat)
		Batch.LandscapeSplat->Bind();

	if (Batch.bBindViewConstants)
		RenderCommand::BindConstantBuffer(0, ViewCB.get(), EShaderBindFlagBits::Vertex);
	for (int32 Index = 0; Index < Batch.Textures.Num(); ++Index)
		RenderCommand::BindShaderResource(Index, Batch.Textures[Index].Texture,
		                                  Batch.Textures[Index].Stages);

	RenderCommand::BindSamplerState(0, Batch.Sampler, Batch.SamplerStages);

	if (Batch.MaterialDataSize)
	{
		RenderCommand::UpdateBufferData(MaterialCB.get(), Batch.MaterialData.data(), Batch.MaterialDataSize);
		RenderCommand::BindConstantBuffer(Batch.MaterialSlot, MaterialCB.get(), Batch.MaterialStages);
	}
}

void FRenderer::BindObject(const FMeshDrawBatch& Batch, const FMeshDrawBatch::FItem& Item)
{
	if (Batch.bUseObjectSlots && bUsePerObjectSlots && PerObjectSlotCB &&
	    Item.ObjectSlot != InvalidObjectSlot)
	{
		RenderCommand::BindConstantBufferRange(Batch.ObjectBindingSlot, PerObjectSlotCB.get(),
		                                       Item.ObjectSlot * PerObjectSlotConstants, PerObjectSlotConstants, Batch.ObjectStages);
	}
	else
	{
		RenderCommand::UpdateBufferData(ObjectCB.get(), Item.ObjectData.data(), Item.ObjectDataSize);
		RenderCommand::BindConstantBuffer(Batch.ObjectBindingSlot, ObjectCB.get(), Batch.ObjectStages);
	}
}

void FRenderer::DrawMeshes(std::span<const FMeshDrawBatch> Batches, FRenderStats* MainViewStats)
{
	uint32 PreviousTextureCount = 0;
	for (const FMeshDrawBatch& Batch : Batches)
	{
		BindBatch(Batch);
		const uint32 TextureCount = static_cast<uint32>(Batch.Textures.Num());
		if (PreviousTextureCount > TextureCount)
			RenderCommand::UnbindShaderResources(TextureCount,
			                                     PreviousTextureCount - TextureCount,
			                                     EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);

		PreviousTextureCount = TextureCount;
		for (const FMeshDrawBatch::FItem& Item : Batch.Items)
		{
			BindObject(Batch, Item);
			if (Item.InstanceCount > 0)
				RenderCommand::DrawIndexedInstanced(Item.IndexCount, Item.InstanceCount, Item.StartIndex);
			else
				RenderCommand::DrawIndexed(Item.IndexCount, Item.StartIndex);
			if (MainViewStats && Item.IndexCount > 0 &&
			    Batch.VertexFactory->GetType() == EVertexFactoryType::Landscape)
			{
				++MainViewStats->LandscapeMainDrawCalls;
				if (Item.Proxy)
					MainViewStats->LandscapeDrawnProxies.AddUnique(Item.Proxy);
			}
		}
	}
}

// 사진 필터의 드로우 상수 버퍼가 준비됐는지 확인한다.
bool FRenderer::HasPhotoFilterConstants() const
{
	return PhotoFilterConstants && PhotoFilterConstants->GetBuffer();
}

// 현재 입력 화면의 사진 프레임에 선택한 스타일을 한 번 적용한다.
void FRenderer::DrawPhotoFilter(const FPipelineState& Pipeline, const FSceneView& View)
{
	const FRect& Rect = View.PhotoFilterRect;
	const FPhotoFilterConstants Data{{Rect.X, Rect.Y, Rect.Width, Rect.Height}, static_cast<uint32>(View.PhotoFilterStyle)};
	RenderCommand::UpdateBufferData(PhotoFilterConstants.get(), &Data, sizeof(Data));
	RenderCommand::BindPipelineState(Pipeline);
	RenderCommand::BindConstantBuffer(0, PhotoFilterConstants.get(), EShaderBindFlagBits::Pixel);
	RenderCommand::BindVertexBuffer(nullptr);
	RenderCommand::Draw(3);
	RenderCommand::BindConstantBuffer(0, nullptr, EShaderBindFlagBits::Pixel);
}

bool FRenderer::HasRewindVhsConstants() const
{
	return RewindVhsConstants && RewindVhsConstants->GetBuffer();
}

void FRenderer::DrawRewindVhs(const FPipelineState& Pipeline, const FTexture2D& SceneColor, float Strength, float TimeSeconds, float BandPhase)
{
	const FRewindVhsConstants Data{1.0f / SceneColor.GetWidth(), 1.0f / SceneColor.GetHeight(), Strength, TimeSeconds, BandPhase, {}};
	RenderCommand::UpdateBufferData(RewindVhsConstants.get(), &Data, sizeof(Data));
	RenderCommand::BindPipelineState(Pipeline);
	RenderCommand::BindVertexBuffer(nullptr);
	RenderCommand::BindSamplerState(0, ESamplerState::LinearClamp, EShaderBindFlagBits::Pixel);
	RenderCommand::BindConstantBuffer(0, RewindVhsConstants.get(), EShaderBindFlagBits::Pixel);
	// The render graph has bound the input texture to slot 0.
	RenderCommand::Draw(3);
	RenderCommand::UnbindShaderResources(0, 1, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	RenderCommand::BindConstantBuffer(0, nullptr, EShaderBindFlagBits::Pixel);
}

void FRenderer::EnsurePerObjectSlotCapacity(uint32 SlotCount)
{
	if (SlotCount <= PerObjectSlotCapacity)
		return;
	uint32 NewCapacity = std::max(PerObjectSlotCapacity * 2, MinPerObjectSlots);
	while (NewCapacity < SlotCount)
		NewCapacity *= 2;
	PerObjectSlotCB = RenderCommand::CreateConstantBuffer(NewCapacity * ObjectSlotBytes);
	if (!PerObjectSlotCB || !PerObjectSlotCB->GetBuffer())
	{
		KRS_LOG(Warning, "Per-object constant buffer creation failed; using per-draw updates.");
		PerObjectSlotCB.reset();
		PerObjectSlotCapacity = 0;
		return;
	}
	PerObjectSlotCapacity = NewCapacity;
}

uint8* FRenderer::BeginObjectConstants(uint32 MaxSlots)
{
	if (!bUsePerObjectSlots || MaxSlots == 0)
		return nullptr;
	EnsurePerObjectSlotCapacity(MaxSlots);
	if (!PerObjectSlotCB)
	{
		bUsePerObjectSlots = false;
		return nullptr;
	}
	uint8* Destination = static_cast<uint8*>(RenderCommand::MapWriteDiscard(PerObjectSlotCB.get()));
	if (!Destination)
		bUsePerObjectSlots = false;
	return Destination;
}

void FRenderer::EndObjectConstants()
{
	if (PerObjectSlotCB)
		RenderCommand::Unmap(PerObjectSlotCB.get());
}

void FRenderer::InitScenePasses()
{
	// 스카이 배경 파노라마(엔진 콘텐츠). 로드에 실패하면 배경은 검정으로 남는다.
	// 셰이더만 준비됐으면 객체는 남겨 둔다. 레벨의 SkySphere 텍스처는 기본 파노라마 없이도 그릴 수 있다.
	Skybox = MakeUnique<FSkyboxRenderer>();
	if (!Skybox->Init(FPaths::EngineFileUtf8("EngineResources/SkySphere/Sky.hdr")))
	{
		KRS_LOG(Warning, "Skybox panorama not loaded");
		if (!Skybox->HasShader())
			Skybox.reset();
	}
	PreviewSkybox = MakeUnique<FSkyboxRenderer>();
	if (!PreviewSkybox->Init(FPaths::EngineFileUtf8("EngineResources/SkySphere/PreViewer.hdr")))
	{
		KRS_LOG(Warning, "Preview skybox panorama not loaded");
		PreviewSkybox.reset();
	}
	HeightFog = MakeUnique<FHeightFogRenderer>();
	HeightFog->Init(this);

	FXAA = MakeUnique<FFXAARenderer>();
	FXAA->Init(this);
	
	DOF = MakeUnique<FDOFRenderer>();
	DOF->Init();

	ExposureMeter = MakeUnique<FExposureMeterRenderer>();
	ExposureMeter->Init(this);
	LensFlare = MakeUnique<FLensFlareRenderer>();
	LensFlare->Init(this);
	
	CameraOverlay = MakeUnique<FCameraOverlayRenderer>();
	CameraOverlay->Init(this);
	
	ToneMapConstants = RenderCommand::CreateConstantBuffer(sizeof(FToneMapData));
	RewindVhsConstants = RenderCommand::CreateConstantBuffer(sizeof(FRewindVhsConstants));
	PhotoFilterConstants = RenderCommand::CreateConstantBuffer(sizeof(FPhotoFilterConstants));
	DecalConstants = RenderCommand::CreateConstantBuffer(sizeof(FDecalData));
	SceneText = MakeUnique<FTextRenderer>();
	SceneText->Init();
}
