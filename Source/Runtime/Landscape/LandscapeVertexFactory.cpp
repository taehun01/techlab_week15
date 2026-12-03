#include "EnginePCH.h"
#include "LandscapeVertexFactory.h"
#include "Render/Buffer.h"
#include "Render/RenderCommand.h"

FLandscapeVertexFactory::~FLandscapeVertexFactory() = default;

bool FLandscapeVertexFactory::Init(TSharedPtr<const FLandscapeSharedBuffers> InGrid,
                                   TSharedPtr<const FLandscapeHeightmapResource> InHeightmap, int32 BaseX, int32 BaseY, int32 LOD)
{
	if (!InGrid || !InHeightmap || !InHeightmap->GetSRV() || BaseX < 0 || BaseY < 0 || LOD < 0 || LOD >= InGrid->GetNumLODs() ||
	    uint64(BaseX) + InGrid->GetConfig().GetComponentSizeQuads() >= InHeightmap->GetSizeX() ||
	    uint64(BaseY) + InGrid->GetConfig().GetComponentSizeQuads() >= InHeightmap->GetSizeY())
		return false;
	auto Constants = RenderCommand::CreateConstantBuffer(sizeof(FLandscapeVertexParameters));
	if (!Constants || !Constants->GetBuffer())
		return false;
	FLandscapeVertexParameters Data{uint32(BaseX), uint32(BaseY), InHeightmap->GetSizeX(), InHeightmap->GetSizeY(),
	    uint32(InGrid->GetConfig().SubsectionSizeQuads), uint32(InGrid->GetConfig().NumSubsections),
	    InHeightmap->GetLayer(BaseX, BaseY), uint32(InGrid->GetNumLODs())};
	RenderCommand::UpdateBufferData(Constants.get(), &Data, sizeof(Data));
	Grid = std::move(InGrid);
	Heightmap = std::move(InHeightmap);
	Parameters = std::move(Constants);
	VertexBuffer = Grid->GetVertexBuffer();
	IndexBuffer = Grid->GetIndexBuffer(LOD);
	return true;
}

void FLandscapeVertexFactory::Bind() const
{
	FVertexFactory::Bind();
	ID3D11ShaderResourceView* SRV = Heightmap->GetSRV();
	RenderCommand::BindShaderResources(LandscapeHeightmapSlot, &SRV, 1, EShaderBindFlagBits::Vertex);
	RenderCommand::BindConstantBuffer(LandscapeConstantsSlot, Parameters.get(), EShaderBindFlagBits::Vertex);
}
