#pragma once

#include "Math/Matrix.h"
#include "Math/Vector4.h"

constexpr uint32 ObjectSlotBytes = 256;

struct FPerObjectConstants
{
	FMatrix World;
	FMatrix NormalMatrix;
	FVector4 ShadowFlags; // x: bReceiveShadow
};

inline FPerObjectConstants MakePerObjectConstants(const FMatrix& World, bool bReceiveShadow = true)
{
	FPerObjectConstants Result{};
	Result.World = World;
	Result.NormalMatrix = World.Inverse().GetTransposed();
	Result.ShadowFlags.X = bReceiveShadow ? 1.0f : 0.0f;
	return Result;
}

static_assert(sizeof(FPerObjectConstants) == sizeof(FMatrix) * 2 + sizeof(FVector4));
static_assert(sizeof(FPerObjectConstants) <= ObjectSlotBytes);

// UberLit.hlsl의 PerObject(b0)와 MaterialParams(b2)에 대응한다.
struct FForwardObjectConstants
{
	FMatrix World;
	FMatrix View;
	FMatrix Projection;
	FMatrix NormalMatrix;
	FVector4 ShadowFlags; // x: 그림자 수신, y: 디버그 웨이트 본 번호 + 1 (0이면 끔), z: 히트맵 와이어프레임 오버레이 (0: 솔리드, 1: 틴트, 2: 흰색), w: 에디터 아이콘 언릿
	FVector4 OutlineParams; // x: 오브젝트 ID (0이면 외곽선 비활성), y: 화면 픽셀 단위 외곽선 두께
};

struct FForwardMaterialConstants
{
	FVector4 BaseColor;
	FVector4 Emissive;
	FVector4 SurfaceParams;
	FVector4 UVTransform;
	FVector4 SpecularColorShininess;
	FVector4 FrozenLightDirEnabled;       // xyz: 월드 공간 광원 전방 방향, w: 1 고정 광원, 2 섀도 맵 포함
	FVector4 FrozenLightColorIntensity;   // xyz: 선형 RGB, w: 강도
	FVector4 FrozenAmbientColorIntensity; // xyz: 선형 RGB, w: 강도
	FMatrix FrozenPhotoWorldToShadowClip;
};

static_assert(sizeof(FForwardObjectConstants) == 288);
static_assert(sizeof(FForwardMaterialConstants) == 192);
static_assert(offsetof(FForwardMaterialConstants, SpecularColorShininess) == 64);
