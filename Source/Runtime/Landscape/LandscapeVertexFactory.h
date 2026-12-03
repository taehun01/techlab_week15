#pragma once

#include "Render/VertexFactory.h"
#include "LandscapeHeightmap.h"
#include "LandscapeRender.h"

inline constexpr uint32 LandscapeHeightmapSlot = 16; // VS t16, 머티리얼/스키닝 슬롯과 분리
inline constexpr uint32 LandscapeConstantsSlot = 12; // VS b12
inline constexpr uint32 LandscapeLODConstantsSlot = 11; // Per-view draw parameters.

struct alignas(16) FLandscapeVertexParameters
{
	uint32 BaseX, BaseY, SizeX, SizeY;
	uint32 SubsectionSizeQuads, NumSubsections, HeightmapLayer, NumLODs;
};
static_assert(sizeof(FLandscapeVertexParameters) == 32);

class FLandscapeVertexFactory : public FVertexFactory
{
public:
	~FLandscapeVertexFactory() override;
	bool Init(TSharedPtr<const FLandscapeSharedBuffers> InGrid,
	          TSharedPtr<const FLandscapeHeightmapResource> InHeightmap, int32 BaseX, int32 BaseY, int32 LOD = 0);
	EVertexFactoryType GetType() const override { return EVertexFactoryType::Landscape; }
	void Bind() const override;

private:
	TSharedPtr<const FLandscapeSharedBuffers> Grid;
	TSharedPtr<const FLandscapeHeightmapResource> Heightmap;
	TUniquePtr<class FConstantBuffer> Parameters;
};
