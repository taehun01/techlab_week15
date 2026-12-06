#include "EnginePCH.h"
#include "Render/SceneLightResources.h"
#include "Render/RenderCommand.h"
#include "Render/MeshPassProcessor.h"
#include "Render/Renderer.h"
#include "Components/LightComponentBase.h"
#include "SceneRenderData.h"
#include "Render/ShadowRendering.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
	// 지정된 크기와 슬라이스 수로 그림자 깊이 아틀라스를 만든다.
	TUniquePtr<FTexture2DArray> CreateShadowDepthAtlas(uint32 Size, uint32 SliceCount)
	{
		FTextureDesc Desc{};
		Desc.Width = Size;
		Desc.Height = Size;
		Desc.ArraySize = SliceCount;
		Desc.BindFlags = ETextureBindFlags::DepthStencil | ETextureBindFlags::ShaderResource;
		Desc.Format = ETextureFormat::R32_Typeless;
		return RenderCommand::CreateTexture2DArray(Desc);
	}

	// 용량이 모자랄 때만 두 배로 키우고 Map 한 번으로 채운다.
	bool UploadStructured(TUniquePtr<FStructuredBuffer>& Buffer, const void* Data, uint32 Count, uint32 Stride)
	{
		if (!Count)
			return true;
		if (!Buffer || Buffer->GetCapacity() < Count)
		{
			const uint32 PreviousCapacity = Buffer ? Buffer->GetCapacity() : 0;
			const uint32 Maximum = UINT32_MAX / Stride;
			const uint32 Doubled = PreviousCapacity <= Maximum / 2
			                           ? std::max(1u, PreviousCapacity * 2)
			                           : Maximum;
			auto NewBuffer = RenderCommand::CreateDynamicStructuredBuffer(std::max(Count, Doubled), Stride);
			if (!NewBuffer || !NewBuffer->GetBuffer() || !NewBuffer->GetSRV())
				return false;
			Buffer = std::move(NewBuffer);
		}
		void* Destination = RenderCommand::MapWriteDiscard(Buffer.get());
		if (!Destination)
			return false;
		std::memcpy(Destination, Data, static_cast<size_t>(Count) * Stride);
		RenderCommand::Unmap(Buffer.get());
		return true;
	}
}

bool FSceneLightResources::Init()
{
	if (bInitialized)
		return true;

	ForwardLightCB = RenderCommand::CreateConstantBuffer(sizeof(FForwardLightingConstants));
	ShadowDepthPassCB = RenderCommand::CreateConstantBuffer(sizeof(FShadowDepthPassConstants));
	ShadowProjectionCB = RenderCommand::CreateConstantBuffer(sizeof(FShadowProjectionConstants));

	if (!ForwardTileGrid.Init())
		KRS_LOG(Warning, "Forward tile culling compute shader unavailable");
	bInitialized = ForwardLightCB && ShadowDepthPassCB && ShadowProjectionCB;
	return bInitialized;
}

bool FSceneLightResources::UploadViewLights(const TArray<FLightRenderParameters>& Lights)
{
	return UploadStructured(SceneLightBuffer, Lights.GetData(), Lights.Num(), sizeof(FLightRenderParameters));
}

void FSceneLightResources::CreateShadowDepthAtlasIfNeed(uint32 SliceCount)
{
	SliceCount = std::max(SliceCount, 1u);
	if (ShadowDepthAtlas && ShadowDepthAtlas->GetArraySize() >= SliceCount)
		return;

	ShadowDepthAtlas = CreateShadowDepthAtlas(ShadowAtlasSize, SliceCount);
}

// 현재 뷰에서 선택한 포탈들이 프레임마다 같은 한 장의 아틀라스를 사용한다.
FTexture2DArray* FSceneLightResources::GetOrCreatePortalShadowDepthAtlas()
{
	if (!PortalShadowDepthAtlas)
	{
		auto Atlas = CreateShadowDepthAtlas(PortalShadowAtlasSize, 1);
		if (Atlas && Atlas->GetSRV() && Atlas->GetDSV() && Atlas->GetDSV(0))
			PortalShadowDepthAtlas = std::move(Atlas);
	}
	return PortalShadowDepthAtlas.get();
}
