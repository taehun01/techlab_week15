#include "EnginePCH.h"
#include "TriangleBatcher.h"

#include "RenderCommand.h"
#include "RenderResourceManager.h"

#include <algorithm>

bool FTriangleBatcher::Init()
{
	PipelineState.Shader			= FRenderResourceManager::GetShaderProgram("EngineResources/Shaders/BoundingBoxShader.hlsl");
	PipelineState.Topology			= EPrimitiveTopology::TriangleList;
	PipelineState.RasterizerState	= ERasterizerState::SolidNone;		// 양면
	PipelineState.BlendState		= EBlendState::AlphaBlend;			// 반투명
	PipelineState.DepthStencilState	= EDepthStencilState::ReadOnly;		// 깊이는 검사만

	VertexBuffer = RenderCommand::CreateDynamicVertexBuffer(sizeof(FTriangleBatchVertex) * MaxBatchVertices, sizeof(FTriangleBatchVertex));
	ConstantBuffer = RenderCommand::CreateConstantBuffer(sizeof(FMatrix));

	return PipelineState.Shader && VertexBuffer && ConstantBuffer;
}

void FTriangleBatcher::BeginFrame()
{
	Vertices.Reset();
}

void FTriangleBatcher::AddTriangle(const FVector& A, const FVector& B, const FVector& C, const FVector4& Color)
{
	Vertices.Add({A, FVector2(), Color});
	Vertices.Add({B, FVector2(), Color});
	Vertices.Add({C, FVector2(), Color});
}

void FTriangleBatcher::OnRender(const FMatrix& ViewProjection)
{
	if (Vertices.IsEmpty() || !PipelineState.Shader || !VertexBuffer || !ConstantBuffer)
		return;

	RenderCommand::UpdateBufferData(ConstantBuffer.get(), &ViewProjection, sizeof(ViewProjection));
	RenderCommand::BindPipelineState(PipelineState);
	RenderCommand::BindVertexBuffer(VertexBuffer.get());
	RenderCommand::BindConstantBuffer(0, ConstantBuffer.get(), EShaderBindFlagBits::Vertex);

	// 버퍼보다 많으면 나눠 그린다.
	const uint32 TotalCount = static_cast<uint32>(Vertices.Num());
	for (uint32 Start = 0; Start < TotalCount; Start += MaxBatchVertices)
	{
		const uint32 Count = std::min(TotalCount - Start, MaxBatchVertices);
		RenderCommand::UpdateBufferData(VertexBuffer.get(), Vertices.GetData() + Start, sizeof(FTriangleBatchVertex) * Count);
		RenderCommand::Draw(Count);
	}
}