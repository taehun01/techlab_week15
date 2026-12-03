#pragma once

#include "Buffer.h"
#include "PipelineState.h"
#include "Vertex.h"

// BoundingBoxShader.hlsl의 정점 입력과 같은 배치
struct FTriangleBatchVertex
{
	FVector Position	= FVector();
	FVector2 UV			= FVector2();
	FVector4 Color		= FVector4();
};

// 디버그 삼각형을 모아 그린다.
class FTriangleBatcher
{
public:
	bool Init();
	void BeginFrame();
	void AddTriangle(const FVector& A, const FVector& B, const FVector& C, const FVector4& Color);
	void OnRender(const FMatrix& ViewProjection);

private:
	// 삼각형이 중간에 잘리지 않도록 3의 배수로 둔다.
	static constexpr uint32 MaxBatchVertices = 65535;

	FPipelineState PipelineState;
	TArray<FTriangleBatchVertex> Vertices;
	TUniquePtr<FVertexBuffer> VertexBuffer;
	TUniquePtr<FConstantBuffer> ConstantBuffer;
};