#pragma once

#include "RenderDevice.h"
#include "RenderTypes.h"

class FBuffer;
class FStructuredBuffer;
class UStaticMesh;
class UTexture2D;
class FTexture2DArray;
class FShaderProgram;
class FVertexShader;
class FPixelShader;
class FComputeShader;

enum class EShaderBindFlagBits : uint32
{
	None = 0,
	Vertex = 1,
	Geometry = 1 << 2,
	Domain = 1 << 3,
	Hull = 1 << 4,
	Pixel = 1 << 5,
	Compute = 1 << 6
};

DEFINE_ENUM_OPERATORS(EShaderBindFlagBits);

class RenderCommand
{
public:
	static void Init(FRenderDevice* InRenderDevice);
	static bool IsInitialized() { return RenderDevice != nullptr; }

	static TUniquePtr<FVertexBuffer> CreateStaticVertexBuffer(const void* InVertices, uint32 InSize, uint32 Stride);
	static TUniquePtr<FVertexBuffer> CreateDynamicVertexBuffer(uint32 MaxSize, uint32 Stride);

	static TUniquePtr<FIndexBuffer> CreateStaticIndexBuffer(const uint32* InIndices, uint32 MaxIndexCount);
	static TUniquePtr<FIndexBuffer> CreateDynamicIndexBuffer(uint32 MaxIndexCount);

	static TUniquePtr<FConstantBuffer> CreateConstantBuffer(uint32 BufferSize);
	static TUniquePtr<FStructuredBuffer> CreateDynamicStructuredBuffer(uint32 Capacity, uint32 Stride);
	static TUniquePtr<FStructuredBuffer> CreateRWStructuredBuffer(uint32 Stride, uint32 Count);

	static TUniquePtr<FTexture2D> CreateTexture2D(const FTextureDesc& Desc, const void* InitialData = nullptr);
	// 포맷은 Desc.Format 대신 Image의 포맷을 쓴다.
	static TUniquePtr<FTexture2D> CreateTexture2D(const FTextureDesc& Desc, const FImageData& Image);
	static TUniquePtr<FTexture2DArray> CreateTexture2DArray(const FTextureDesc& Desc, const void* InitialData = nullptr);
	// ArraySize는 면 개수(6)로 고정된다.

	static TUniquePtr<FVertexShader> CreateVertexShader(const FShaderByteCode& ByteCode,
	                                                    std::span<const D3D11_INPUT_ELEMENT_DESC> Elements = {});
	static TUniquePtr<FPixelShader> CreatePixelShader(const FShaderByteCode& ByteCode);
	static TUniquePtr<FComputeShader> CreateComputeShader(const FShaderByteCode& ByteCode);

	static void BindPipelineState(const FPipelineState& PipelineState);

	static void BindMesh(UStaticMesh* Mesh);

	static void BindShaderProgram(FShaderProgram* Shader);

	static void Draw(uint32 VertexCount, uint32 StartIndexLocation = 0);
	static void DrawIndexed(uint32 IndexCount, uint32 StartIndexLocation = 0, int32 BaseVertexLocation = 0);

	template <typename T>
	static void UpdateBufferData(FBuffer* InBuffer, T* Data)
	{
		UpdateBufferData(InBuffer, Data, sizeof(T));
	}
	static void UpdateBufferData(FBuffer* InBuffer, const void* Data, uint32 DataSize);

	static void BindVertexBuffer(FVertexBuffer* VertexBuffer);
	static void BindIndexBuffer(FIndexBuffer* IndexBuffer);
	// null 버퍼를 전달하면 해당 슬롯의 바인딩을 해제한다.
	static void BindConstantBuffer(uint32 Slot, FConstantBuffer* ConstantBuffer, EShaderBindFlagBits FlagBits);

	// 상수 버퍼의 일부 구간만 바인딩한다. FirstConstant·NumConstants는 16바이트 단위이며 16의 배수여야 한다.
	static bool SupportsConstantBufferOffsets();
	static void BindConstantBufferRange(uint32 Slot, FConstantBuffer* ConstantBuffer, uint32 FirstConstant, uint32 NumConstants, EShaderBindFlagBits FlagBits);

	// 한 번의 Map으로 버퍼 전체를 채울 때 쓴다. 반환 포인터에는 순차적으로 쓰기만 해야 한다.
	static void* MapWriteDiscard(FBuffer* InBuffer);
	static void Unmap(FBuffer* InBuffer);
	static void BindShaderResource(uint32 Slot, FTexture2D* Texture2D, EShaderBindFlagBits FlagBits);
	static void BindShaderResource(uint32 Slot, UTexture2D* Texture2D, EShaderBindFlagBits FlagBits);
	static void BindShaderResources(uint32 FirstSolt, ID3D11ShaderResourceView* const* SRVs, uint32 Count, EShaderBindFlagBits FlagBits);
	static void BindShaderResource(uint32 Slot, const FStructuredBuffer* StructuredBuffer, EShaderBindFlagBits FlagBits);
	static void UnbindShaderResources(uint32 FirstSlot, uint32 Count, EShaderBindFlagBits FlagBits);

	static void BindInstanceBuffer(FVertexBuffer* InstanceBuffer);
	static void DrawIndexedInstanced(uint32 IndexCountPerInstance, uint32 InstanceCount, uint32 StartIndexLocation = 0, int32 BaseVertexLocation = 0, uint32 StartInstanceLocation = 0);

	static void BeginRenderPass(FTexture2D* ColorTarget, FTexture2D* DepthTarget, uint32 Width, uint32 Height);
	static void BindRenderPassNoClear(FTexture2D* ColorTarget, FTexture2D* DepthTarget, uint32 Width, uint32 Height);
	static void EndRenderPass();
	static void ClearDepthStencil(FTexture2D* DepthStencilTexture, float Depth = 1.0f, uint8 Stencil = 0);
	static void SetRenderTargets(FTexture2D* ColorTarget, FTexture2D* DepthTarget);
	// DepthTarget이 텍스처 배열이면 DepthArraySlice 번째 슬라이스를 깊이 타겟으로 쓴다.
	static void SetRenderTargets(uint32 ColorTargetCount, FTexture2D* const* ColorTargets, FTexture2D* DepthTarget, uint32 DepthArraySlice = 0);
	static void ClearRenderTarget(FTexture2D* ColorTarget, const float (&Color)[4]);

	// 크기·포맷이 같은 두 텍스처의 내용을 통째로 복사한다.
	static void CopyTexture(FTexture2D* Dst, FTexture2D* Src);

	static void SetViewport(uint32 InX, uint32 InY, uint32 InWidth, uint32 InHeight);

	static void SetRasterizerState(ERasterizerState State);
	static void SetBlendState(EBlendState State);
	static void SetDepthStencilState(EDepthStencilState State);
	static void BindSamplerState(uint32 Slot, ESamplerState SamplerState, EShaderBindFlagBits FlagBits);

	// Compute Shader Commands
	//  null을 전달하면 컴퓨트 셰이더 바인딩을 해제한다.
	static void BindComputeShader(FComputeShader* ComputeShader);
	static void Dispatch(uint32 ThreadGroupCountX, uint32 ThreadGroupCountY, uint32 ThreadGroupCountZ);
	static void BindUnorderedAccess(uint32 Slot, FStructuredBuffer* StructuredBuffer);
	static void UnbindUnorderedAccess(uint32 Slot);
	static void ClearUnorderedAccess(FStructuredBuffer* StructuredBuffer, uint32 Value = 0);

	static void SetPrimitiveTopology(EPrimitiveTopology Topology);

private:
	inline static FRenderDevice* RenderDevice = nullptr;
};
