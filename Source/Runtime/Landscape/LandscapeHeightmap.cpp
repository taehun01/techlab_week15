#include "EnginePCH.h"
#include "LandscapeHeightmap.h"
#include <cmath>
#include <algorithm>

bool LandscapeRender::PackHeightmap(const FLandscapeHeightfieldData& Source, TArray<FLandscapeHeightmapTexel>& OutTexels)
{
	OutTexels.Reset();
	if (!Source.IsValid())
		return false;
	OutTexels.SetNum(Source.Heights.Num());
	for (int32 Y = 0; Y < Source.SizeY; ++Y)
		for (int32 X = 0; X < Source.SizeX; ++X)
		{
			const uint16 Height = Source.GetRawHeight(X, Y);
			FVector TX, TY, N;
			LandscapeDataAccess::GetLocalTangentVectors(Source, X, Y, TX, TY, N);
			auto Encode = [](float Value) { return uint8(std::lround(std::clamp(Value * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f)); };
			OutTexels[Y * Source.SizeX + X] = {uint8(Height >> 8), uint8(Height & 255), Encode(N.X), Encode(N.Y)};
		}
	return true;
}

bool LandscapeRender::BuildHeightmapMips(const FLandscapeHeightfieldData& Source, const FLandscapeGridConfig& Config,
                                        TArray<FHeightmapMip>& OutMips)
{
	OutMips.Reset();
	if (!Source.IsValid() || !Config.IsSupported())
		return false;
	const int32 Q = Config.SubsectionSizeQuads, N = Config.NumSubsections, C = Config.GetComponentSizeQuads();
	if ((Source.SizeX - 1) % C || (Source.SizeY - 1) % C)
		return false;
	const int32 CX = (Source.SizeX - 1) / C, CY = (Source.SizeY - 1) / C;
	if (int64(CX) * CY > D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION)
		return false;
	TArray<FLandscapeHeightmapTexel> Packed;
	if (!PackHeightmap(Source, Packed))
		return false;
	OutMips.SetNum(Config.GetNumLODs());
	for (int32 LOD = 0; LOD < OutMips.Num(); ++LOD)
	{
		auto& Mip = OutMips[LOD];
		const int32 V = (Q + 1) >> LOD;
		Mip.Size = V * N;
		Mip.Texels.SetNum(CX * CY * Mip.Size * Mip.Size);
		for (int32 Layer = 0; Layer < CX * CY; ++Layer)
			for (int32 SY = 0; SY < N; ++SY)
				for (int32 SX = 0; SX < N; ++SX)
					for (int32 Y = 0; Y < V; ++Y)
						for (int32 X = 0; X < V; ++X)
						{
							auto& Dest = Mip.Texels[(Layer * Mip.Size + SY * V + Y) * Mip.Size + SX * V + X];
							if (LOD == 0)
							{
								Dest = Packed[((Layer / CX) * C + SY * Q + Y) * Source.SizeX + (Layer % CX) * C + SX * Q + X];
								continue;
							}
							// Resample within each tile, preserving endpoints and shared edges.
							// Interpolate decoded uint16 heights, never the packed RG channels.
							const auto& Prev = OutMips[LOD - 1];
							const int32 PV = V * 2;
							const float PX = float(X) * (PV - 1) / (V - 1), PY = float(Y) * (PV - 1) / (V - 1);
							const int32 X0 = int32(PX), Y0 = int32(PY);
							const float FX = PX - X0, FY = PY - Y0;
							auto Read = [&](int32 IX, int32 IY) -> const FLandscapeHeightmapTexel&
							{
								return Prev.Texels[(Layer * Prev.Size + SY * PV + std::min(IY, PV - 1)) * Prev.Size + SX * PV + std::min(IX, PV - 1)];
							};
							const auto& A = Read(X0, Y0); const auto& B = Read(X0 + 1, Y0);
							const auto& D = Read(X0, Y0 + 1); const auto& E = Read(X0 + 1, Y0 + 1);
							auto Blend = [&](float AV, float BV, float DV, float EV)
							{
								return std::lround((AV + (BV - AV) * FX) * (1 - FY) + (DV + (EV - DV) * FX) * FY);
							};
							auto Height = [](const FLandscapeHeightmapTexel& T) { return (uint32(T.HeightHigh) << 8) | T.HeightLow; };
							const uint16 H = uint16(Blend(float(Height(A)), float(Height(B)), float(Height(D)), float(Height(E))));
							Dest = {uint8(H >> 8), uint8(H & 255), uint8(Blend(A.NormalX, B.NormalX, D.NormalX, E.NormalX)),
							        uint8(Blend(A.NormalY, B.NormalY, D.NormalY, E.NormalY))};
						}
	}
	return true;
}

TSharedPtr<const FLandscapeHeightmapResource> FLandscapeHeightmapResource::Create(ID3D11Device* Device,
    const FLandscapeHeightfieldData& Source, const FLandscapeGridConfig& Config)
{
	if (!Device)
		return nullptr;
	TArray<LandscapeRender::FHeightmapMip> Mips;
	if (!LandscapeRender::BuildHeightmapMips(Source, Config, Mips))
		return nullptr;
	auto Resource = MakeShared<FLandscapeHeightmapResource>();
	D3D11_TEXTURE2D_DESC Desc{};
	Desc.Width = Desc.Height = Mips[0].Size;
	Desc.MipLevels = Mips.Num();
	Desc.ArraySize = ((Source.SizeX - 1) / Config.GetComponentSizeQuads()) * ((Source.SizeY - 1) / Config.GetComponentSizeQuads());
	Desc.SampleDesc.Count = 1;
	Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	Desc.Usage = D3D11_USAGE_IMMUTABLE;
	Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	TArray<D3D11_SUBRESOURCE_DATA> Data;
	for (uint32 Layer = 0; Layer < Desc.ArraySize; ++Layer)
		for (const auto& Mip : Mips)
			Data.Add({Mip.Texels.GetData() + Layer * Mip.Size * Mip.Size, uint32(Mip.Size * sizeof(FLandscapeHeightmapTexel)), 0});
	// Explicit array view is required even when this landscape has only one component.
	D3D11_SHADER_RESOURCE_VIEW_DESC View{};
	View.Format = Desc.Format;
	View.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
	View.Texture2DArray.MipLevels = Desc.MipLevels;
	View.Texture2DArray.ArraySize = Desc.ArraySize;
	if (FAILED(Device->CreateTexture2D(&Desc, Data.GetData(), &Resource->Texture)) ||
	    FAILED(Device->CreateShaderResourceView(Resource->Texture.Get(), &View, &Resource->SRV)))
	{
		KRS_LOG(Error, "Landscape: failed to upload heightmap texture");
		return nullptr;
	}
	Resource->SizeX = Source.SizeX;
	Resource->SizeY = Source.SizeY;
	Resource->ComponentSizeQuads = Config.GetComponentSizeQuads();
	Resource->ComponentsX = (Source.SizeX - 1) / Resource->ComponentSizeQuads;
	Resource->ComponentsY = (Source.SizeY - 1) / Resource->ComponentSizeQuads;
	return Resource;
}
