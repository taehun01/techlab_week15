#pragma once

#include <d3d11_1.h>
#include <span>
#include "RenderStates.h"
#include "Core/EngineString.h"

class FVertexBuffer;
class FShader;
class FVertexShader;
class FPixelShader;
class FComputeShader;
class FShaderProgram;
struct FShaderByteCode;
struct FImageData;
class FIndexBuffer;
class FConstantBuffer;
class FStructuredBuffer;
class FTexture2D;
class FTexture2DArray;
class FLandscapeSharedBufferCache;
struct FPipelineState;

// Device, DeviceContext
class FRenderDevice
{
public:
	FRenderDevice();
	~FRenderDevice();

	// RenderCommand로 감싸지 않은 D3D11 기능(쿼리·Hi-Z·리소스 충돌 해제 등)을 직접 쓰는 백엔드 코드용.
	static FRenderDevice* Get() { return Instance; }

	ID3D11Device* GetDevice() const { return Device.Get(); }
	ID3D11DeviceContext* GetContext() const { return DeviceContext.Get(); }
	// D3D11.1 상수 버퍼 오프셋 바인딩(VSSetConstantBuffers1)을 지원하지 않으면 nullptr
	ID3D11DeviceContext1* GetContext1() const { return bConstantBufferOffsetting ? DeviceContext1.Get() : nullptr; }
	IDXGIFactory* GetFactory() const { return DXGIFactory.Get(); }

	TUniquePtr<FVertexBuffer> CreateStaticVertexBuffer(const void* InVertices, uint32 InSize, uint32 Stride);
	TUniquePtr<FIndexBuffer> CreateStaticIndexBuffer(const uint32* InIndices, uint32 MaxIndexCount);
	// 같은 디바이스의 지형들이 격자 리소스를 공유한다. 렌더 리소스 생성 스레드에서 사용.
	FLandscapeSharedBufferCache& GetLandscapeSharedBufferCache();

	TUniquePtr<FVertexBuffer> CreateDynamicVertexBuffer(uint32 MaxSize, uint32 Stride);
	TUniquePtr<FIndexBuffer> CreateDynamicIndexBuffer(uint32 MaxIndexCount);

	TUniquePtr<FConstantBuffer> CreateConstantBuffer(uint32 BufferSize);

	TUniquePtr<FStructuredBuffer> CreateDynamicStructuredBuffer(uint32 Stride, uint32 Count);
	TUniquePtr<FStructuredBuffer> CreateRWStructuredBuffer(uint32 Stride, uint32 Count);

	TUniquePtr<FTexture2D> CreateTexture2D(const D3D11_TEXTURE2D_DESC& Desc, const void* InitialData);
	TUniquePtr<FTexture2D> CreateTexture2D(const D3D11_TEXTURE2D_DESC& Desc, const FImageData& Image);
	TUniquePtr<FTexture2DArray> CreateTexture2DArray(const D3D11_TEXTURE2D_DESC& Desc, const void* InitialData);
	TUniquePtr<FTexture2D> LoadDDSTexture(const FString& Path);

	TUniquePtr<FVertexShader> CreateVertexShader(const FShaderByteCode& ByteCode,
	                                             std::span<const D3D11_INPUT_ELEMENT_DESC> Elements = {});
	TUniquePtr<FPixelShader> CreatePixelShader(const FShaderByteCode& ByteCode);
	TUniquePtr<FComputeShader> CreateComputeShader(const FShaderByteCode& ByteCode);

	TUniquePtr<FShaderProgram> CreateShader(const wchar_t* FileName, D3D11_INPUT_ELEMENT_DESC* InLayoutDesc, size_t InLayoutSize);

	inline ID3D11RasterizerState* GetRasterizerState(ERasterizerState State) const { return RasterizerStates[(uint8)State].Get(); }
	inline ID3D11DepthStencilState* GetDepthStencilState(EDepthStencilState State) const { return DepthStencilStates[(uint8)State].Get(); }
	inline ID3D11BlendState* GetBlendState(EBlendState State) const { return BlendStates[(uint8)State].Get(); }
	inline ID3D11SamplerState* GetSamplerState(ESamplerState State) const { return SamplerStates[(uint8)State].Get(); }

	void Shutdown();

private:
	void CreateStates();

	ComPtr<ID3D11Device> Device;
	ComPtr<ID3D11DeviceContext> DeviceContext;
	ComPtr<ID3D11DeviceContext1> DeviceContext1;
	bool bConstantBufferOffsetting = false;
	ComPtr<IDXGIFactory> DXGIFactory;

	D3D_FEATURE_LEVEL FeatureLevel;

	ComPtr<ID3D11RasterizerState> RasterizerStates[(uint8)ERasterizerState::Count];
	ComPtr<ID3D11DepthStencilState> DepthStencilStates[(uint8)EDepthStencilState::Count];
	ComPtr<ID3D11BlendState> BlendStates[(uint8)EBlendState::Count];
	ComPtr<ID3D11SamplerState> SamplerStates[(uint8)ESamplerState::Count];

	inline static FRenderDevice* Instance = nullptr;
	TUniquePtr<FLandscapeSharedBufferCache> LandscapeSharedBufferCache;
};
