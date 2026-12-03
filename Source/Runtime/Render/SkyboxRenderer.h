#pragma once

#include "Buffer.h"
#include "PipelineState.h"
#include "Texture2D.h"

// HLSL의 cbuffer SkyboxConstants와 레이아웃이 일치해야 한다.
// float3 뒤의 한 칸은 16바이트 정렬용 자리를 sRGB 디코딩 플래그로 쓴다.
struct FSkyboxConstants
{
	FMatrix InverseViewProjection;
	FVector CameraPosition;
	float DecodeSRGB = 0.0f; // 1이면 셰이더에서 sRGB -> 선형 변환
};

// 등장방형 파노라마 한 장을 배경으로 그린다.
// 정점 버퍼 없이 전체 화면 삼각형 하나만 그리므로 메시가 필요 없다.
class FSkyboxRenderer
{
public:
	FSkyboxRenderer() = default;
	~FSkyboxRenderer() = default;

	bool Init(const FString& PanoramaPath);

	// 불투명 물체보다 먼저 호출한다. 깊이를 쓰지 않으므로 이후 물체가 위에 그려진다.
	// OverrideTexture가 있으면 기본 파노라마 대신 그 텍스처를 그린다(레벨의 SkySphere 컴포넌트).
	void OnRender(const FMatrix& ViewProjection, const FVector& CameraPosition, FTexture2D* OverrideTexture = nullptr);

	bool HasShader() const { return Shader != nullptr && ConstantBuffer != nullptr; }
	bool IsValid() const { return HasShader() && PanoramaTexture != nullptr; }
	bool CanRender(const FTexture2D* OverrideTexture) const
	{
		return HasShader() && ((OverrideTexture && OverrideTexture->GetSRV()) || PanoramaTexture != nullptr);
	}

private:
	FShaderProgram* Shader = nullptr;
	TUniquePtr<FConstantBuffer> ConstantBuffer;
	TUniquePtr<FTexture2D> PanoramaTexture;
	FPipelineState PipelineState;
	// 텍스처가 sRGB 인코딩 값을 그대로 돌려주는 포맷이라 셰이더에서 디코딩해야 하는지
	bool bDecodeSRGBInShader = false;
};
