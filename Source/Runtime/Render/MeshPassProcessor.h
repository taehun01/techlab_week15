#pragma once

#include "Render/RenderPacket.h"
#include "Render/PipelineState.h"
#include "Render/ObjectConstants.h"
#include "Render/RenderEnums.h"
#include "Render/Buffer.h"
#include "Render/RenderCommand.h"
#include "Containers/Array.h"
#include "Math/Rect.h"
#include "Render/LightRenderData.h"
#include <array>
#include <Engine\PrimitiveSceneProxy.h>

struct FSceneView;
struct FSceneRenderData;
class FScene;
struct FLightRenderParameters;
class FLandscapeSplatResources;

// 한 패스에서 함께 바인딩할 GPU 상태. UObject 메시/재질 포인터는 보관하지 않는다.
struct FMeshDrawBatch
{
	struct FTextureBinding
	{
		UTexture2D* Texture = nullptr;
		EShaderBindFlagBits Stages = EShaderBindFlagBits::Pixel;
	};

	struct FItem
	{
		std::array<uint8, sizeof(FForwardObjectConstants)> ObjectData{};
		uint32 ObjectDataSize = 0;
		uint32 ObjectSlot = InvalidObjectSlot;
		uint32 StartIndex = 0;
		uint32 IndexCount = 0;
		uint32 InstanceCount = 0;
		const void* ObjectKey = nullptr;
		bool bReceivesDecals = true;
		FAABB Bounds{};
		const FPrimitiveSceneProxy* Proxy = nullptr;
	};

	FPipelineState Pipeline;

	const FVertexFactory* VertexFactory = nullptr;
	FLandscapeLODParameters LandscapeLODParams;
	const FLandscapeSplatResources* LandscapeSplat = nullptr;

	TArray<FTextureBinding> Textures;
	ESamplerState Sampler = ESamplerState::LinearClamp;
	EShaderBindFlagBits SamplerStages = EShaderBindFlagBits::Pixel;
	std::array<uint8, sizeof(FForwardMaterialConstants)> MaterialData{};
	uint32 MaterialDataSize = 0;
	uint32 MaterialSlot = 1;
	EShaderBindFlagBits MaterialStages = EShaderBindFlagBits::Pixel;
	uint32 ObjectBindingSlot = 2;
	EShaderBindFlagBits ObjectStages = EShaderBindFlagBits::Vertex;
	bool bUseObjectSlots = true;
	bool bBindViewConstants = true;
	bool bForceWireframe = false;
	// Masked 머티리얼: 깊이 프리패스가 알파 클립을 실행하는 셰이더로 그린다
	bool bIsMasked = false;
	// 깊이 프리패스도 이 배치의 셰이더로 그린다. 머티리얼 스타일이 픽셀을 버릴 때(필름 슬라이스) 쓴다
	bool bDepthUsesOwnShader = false;
	bool bDrawOutline = false;
	// 이미 톤맵·안개가 구워진 사진 배경판(Unlit + bInverseToneMap): HeightFog 이후 원래 색감으로 복원
	bool bIgnoreHeightFog = false;
	TArray<FItem> Items;
};

enum class EMeshPassType : uint8
{
	Opaque,
	Forward,
	Translucent,
	BillboardOpaque,
	WorldNormal,
	LandscapeLODOverlay,
	ShadowDepth,
};

// CPU에서 프록시/패킷을 패스별 GPU 배치로 변환한다. GPU 명령은 호출하지 않는다.
class FMeshPassProcessor
{
public:
	bool Build(const FSceneView& View, const FRenderQueue& Queue,
	           const FSceneRenderData* SceneData, EMeshPassType Pass,
	           TArray<FMeshDrawBatch>& Out, ELightingModel LightingModel = ELightingModel::Gouraud) const;

	// PreTranslation: 그림자 원점 기준으로 옮길 때 World 이동에 더하는 값. 큰 좌표끼리의 뺄셈을 GPU가 아니라 CPU에서 한다.
	bool Build(const TArray<FPrimitiveSceneProxy*>& ShadowMeshes, EPSOType PSOType, TArray<FMeshDrawBatch>& OutBatches,
	           const FVector& PreTranslation = FVector::ZeroVector, const FViewContext* LODView = nullptr);
};
