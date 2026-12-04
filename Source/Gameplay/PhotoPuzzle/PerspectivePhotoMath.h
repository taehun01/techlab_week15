#pragma once

#include "Math/EngineMath.h"
#include "Math/Frustum.h"
#include "Math/Transform.h"
#include "Render/StaticMeshData.h"

namespace PerspectivePhotoMath
{
	struct FFragmentGeometryParams
	{
		float UMin = 0.0f;
		float VMin = 0.0f;
		float UMax = 1.0f;
		float VMax = 1.0f;
		float Depth = 300.0f;
		bool bGeneratePost = true;
	};

	struct FFrameParams
	{
		float FrameDistance = 300.0f;
		float FrameWidth = 240.0f;
		float FrameHeight = 160.0f;
		float FrameBorder = 14.0f;
		float BoardThickness = 5.0f;
		float PostFloorLocalZ = -165.0f;
		float PostWidth = 10.0f;
	};

	// 조각 1개의 분리된 메시 쌍:
	//   PictureMesh: 내부 사진 면(Slot 0) + 사진 뒷면/옆면 나무 커버(Slot 1) — 실체화 시 숨김
	//   FrameMesh  : 속이 빈 바깥쪽 나무 액자 테두리 + 선택적 바닥 지지대(Slot 0) — 실체화 후에도 유지 가능
	struct FFragmentMeshPair
	{
		FStaticMeshData PictureMesh;
		FStaticMeshData FrameMesh;
	};

	// 기준 프레임(X = FrameDistance, 높이 FrameHeight)에 픽셀 단위로 일치하는 수직 FOV(도)를 구한다.
	float ComputeVerticalFovDeg(float FrameDistance, float FrameHeight);

	// 기준 프레임(X = FrameDistance)의 UV(u: 좌->우, v: 상->하)를 깊이 Depth 평면으로 원근 투영한 로컬 좌표를 구한다.
	FVector ProjectFramePoint(float U, float V, float Depth, float FrameDistance, float FrameWidth, float FrameHeight);

	// 원근 조각 1개의 사진 면 메시와 속이 빈 외곽 나무 액자 메시를 분리 생성한다.
	FFragmentMeshPair BuildFragmentMeshPair(const FFragmentGeometryParams& Fragment, const FFrameParams& Frame);

	// 로컬 공간(원점 = 목표 카메라 시점, +X 전방)의 절두체 6평면 볼륨 생성 (안쪽이 양의 반공간)
	FFrustumPlanes BuildLocalCutVolume(float FrameDistance, float FrameWidth, float FrameHeight,
		float CutNearDepth, float CutFarDepth);

	// 카메라 시점(위치·전방 벡터)이 목표 시점 Transform의 허용 오차 내에 있는지 판정한다.
	bool IsViewAligned(const FVector& EyeLocation, const FVector& EyeForward, const FTransform& TargetViewTransform,
		float HorizontalTolerance, float VerticalTolerance, float AngleToleranceDeg);
}
