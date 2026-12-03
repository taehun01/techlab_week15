#include "EnginePCH.h"
#include "LandscapeSplat.h"

#include "Asset/AssetManager.h"
#include "Render/Buffer.h"
#include "Render/RenderCommand.h"
#include "Render/Texture2D.h"
#include "Render/Material.h"
#include <algorithm>
#include <cstring>

static bool HasSRV(const UTexture2D* Texture)
{
	return Texture && Texture->GetResource() && Texture->GetResource()->GetSRV();
}

FLandscapeSplatResources::FLandscapeSplatResources() = default;
FLandscapeSplatResources::~FLandscapeSplatResources() = default;

TSharedPtr<const FLandscapeSplatResources> FLandscapeSplatResources::Create(const FLandscapeSplatDesc& Desc)
{
	// shared로 감싼 새로운 스마트 포인터 생성
	TSharedPtr<FLandscapeSplatResources> Result(new FLandscapeSplatResources());

	// 상수 버퍼를 새로 만든다.
	Result->Parameters = RenderCommand::CreateConstantBuffer(sizeof(FLandscapeSplatParameters));

	if (!Result->Parameters || !Result->Parameters->GetBuffer())
		return nullptr;

	// 등록한 Material과, 기본값으로 사용할 텍스쳐 포인터를 등록한다.
	Result->Materials = Desc.Materials;
	Result->White = UAssetManager::GetAssetByPath<UTexture2D>("WhiteTexture");
	Result->FlatNormal = UAssetManager::GetAssetByPath<UTexture2D>("FlatNormalTexture");

	// SplatMap을 등록한다.
	const bool bEnabled = HasSRV(Desc.SplatMap);
	Result->Textures[0] = bEnabled ? Desc.SplatMap : nullptr;

	// 상수 버퍼에 필요한 값들을 적재한다.
	Result->Data.TileScale = 1.0f / std::max(Desc.TileSize, 1.0f);
	Result->Data.bEnabled = bEnabled ? 1u : 0u;
	Result->Data.bFlipSplatV = Desc.bFlipSplatV ? 1u : 0u;
	Result->RefreshMaterials();
	return Result;
}

void FLandscapeSplatResources::RefreshMaterials() const
{
	FLandscapeSplatParameters NewData = Data;
	for (uint32 Layer = 0; Layer < LandscapeLayerCount; ++Layer)
	{
		// 각 레이어의 Material 마다 Diffuse, Normal 텍스쳐를 가져오고, 파라미터도 가져와서 적용한다.
		const UMaterial* Material = Materials[Layer];
		UTexture2D* Diffuse = Material ? Material->GetBaseColorTexture() : nullptr;
		UTexture2D* Normal = Material ? Material->GetNormalTexture() : nullptr;
		const bool bHasNormal = HasSRV(Normal);
		Textures[1 + Layer] = HasSRV(Diffuse) ? Diffuse : White;
		Textures[1 + LandscapeLayerCount + Layer] = bHasNormal ? Normal : FlatNormal;

		const bool bSNorm = bHasNormal && Normal->GetResource()->GetFormat() == DXGI_FORMAT_BC5_SNORM;
		NewData.LayerBaseColor[Layer] = Material ? Material->BaseColor : FVector4(1.0f, 1.0f, 1.0f, 1.0f);
		NewData.LayerSpecularShininess[Layer] = Material
		                                            ? FVector4(Material->SpecularColor.X, Material->SpecularColor.Y, Material->SpecularColor.Z,
		                                                       std::max(Material->Shininess, 1.0f))
		                                            : FVector4(0.0f, 0.0f, 0.0f, 32.0f);
		NewData.LayerNormalParams[Layer] = FVector4(
		    Material && Material->bFlipNormalY ? -1.0f : 1.0f, bSNorm ? 1.0f : 0.0f, 0.0f, 0.0f);
	}

	if (!bUploaded || std::memcmp(&Data, &NewData, sizeof(Data)) != 0)
	{
		Data = NewData;
		RenderCommand::UpdateBufferData(Parameters.get(), &Data, sizeof(Data));
		bUploaded = true;
	}
}

void FLandscapeSplatResources::Bind() const
{
	RefreshMaterials();

	for (uint32 Index = 0; Index < Textures.size(); ++Index)
		RenderCommand::BindShaderResource(LandscapeSplatTextureSlot + Index, Textures[Index], EShaderBindFlagBits::Pixel);

	RenderCommand::BindConstantBuffer(LandscapeSplatConstantsSlot, Parameters.get(), EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	RenderCommand::BindSamplerState(LandscapeSplatSamplerSlot, ESamplerState::LinearClamp, EShaderBindFlagBits::Pixel);
	RenderCommand::BindSamplerState(LandscapeLayerSamplerSlot, ESamplerState::LinearWrap, EShaderBindFlagBits::Pixel);
}