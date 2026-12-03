#pragma once

#include "LandscapeDataAccess.h"
#include "LandscapeRender.h"
#include <d3d11.h>
#include <wrl/client.h>

// 메모리 순서 RGBA. R/G는 uint16 높이, B/A는 노멀 X/Y이다. sRGB로 해석하지 않는다.
struct FLandscapeHeightmapTexel
{
	uint8 HeightHigh, HeightLow, NormalX, NormalY;
};
static_assert(sizeof(FLandscapeHeightmapTexel) == 4);

namespace LandscapeRender
{
	bool PackHeightmap(const FLandscapeHeightfieldData& Source, TArray<FLandscapeHeightmapTexel>& OutTexels);
	struct FHeightmapMip
	{
		uint32 Size = 0; // Square component slice, containing 1x1 or 2x2 subsection tiles.
		TArray<FLandscapeHeightmapTexel> Texels; // All component slices, row-major.
	};
	bool BuildHeightmapMips(const FLandscapeHeightfieldData& Source, const FLandscapeGridConfig& Config,
	                       TArray<FHeightmapMip>& OutMips);
}

// One array slice per component. Subsection boundaries are duplicated at every mip.
class FLandscapeHeightmapResource
{
public:
	static TSharedPtr<const FLandscapeHeightmapResource> Create(ID3D11Device* Device, const FLandscapeHeightfieldData& Source,
	                                                         const FLandscapeGridConfig& Config);
	ID3D11ShaderResourceView* GetSRV() const { return SRV.Get(); }
	ID3D11Texture2D* GetTexture() const { return Texture.Get(); }
	uint32 GetSizeX() const { return SizeX; }
	uint32 GetSizeY() const { return SizeY; }
	uint32 GetComponentsX() const { return ComponentsX; }
	uint32 GetComponentsY() const { return ComponentsY; }
	uint32 GetLayer(uint32 BaseX, uint32 BaseY) const
	{
		return (BaseY / ComponentSizeQuads) * ComponentsX + BaseX / ComponentSizeQuads;
	}

private:
	uint32 SizeX = 0, SizeY = 0;
	uint32 ComponentsX = 0, ComponentsY = 0, ComponentSizeQuads = 0;
	Microsoft::WRL::ComPtr<ID3D11Texture2D> Texture;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> SRV;
};
