#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PerspectivePhotoMath.h"

#include <cmath>
#include <cstdio>

namespace
{
int Failures = 0;

void Check(bool Condition, const char* Message)
{
	if (!Condition)
	{
		std::fprintf(stderr, "FAIL: %s\n", Message);
		++Failures;
	}
}

bool NearlyEqual(float A, float B, float Eps = 1e-4f)
{
	return std::fabs(A - B) <= Eps;
}

bool PointInsideFrustum(const FVector& Point, const FFrustumPlanes& Volume, float Tolerance = 1e-3f)
{
	for (int32 i = 0; i < 6; ++i)
	{
		const float SignedDist = FVector::Dot(Volume.Planes[i].Normal, Point) + Volume.Planes[i].Distance;
		if (SignedDist < -Tolerance)
			return false;
	}
	return true;
}

void TestPerspectiveRayInvariance()
{
	const float FrameDistance = 300.0f;
	const float FrameWidth = 240.0f;
	const float FrameHeight = 160.0f;

	// 서로 다른 깊이의 조각이 공유하는 경계점 (u=0.45, v=0.52)는 원점 기준 같은 광선 위에 있어야 한다
	const FVector P1 = PerspectivePhotoMath::ProjectFramePoint(0.45f, 0.52f, 160.0f, FrameDistance, FrameWidth, FrameHeight);
	const FVector P2 = PerspectivePhotoMath::ProjectFramePoint(0.45f, 0.52f, 290.0f, FrameDistance, FrameWidth, FrameHeight);

	const FVector Dir1 = P1.GetSafeNormal();
	const FVector Dir2 = P2.GetSafeNormal();
	Check(NearlyEqual(Dir1.X, Dir2.X) && NearlyEqual(Dir1.Y, Dir2.Y) && NearlyEqual(Dir1.Z, Dir2.Z),
		"Shared UV boundary across different depths must project to identical ray direction");

	Check(NearlyEqual(P1.Y / P1.X, P2.Y / P2.X) && NearlyEqual(P1.Z / P1.X, P2.Z / P2.X),
		"Projected screen ratios (Y/X, Z/X) must be depth-invariant");
}

void TestFragmentMeshValidationAndUVs()
{
	PerspectivePhotoMath::FFrameParams Frame;
	Frame.FrameDistance = 225.0f;
	Frame.FrameWidth = 210.0f;
	Frame.FrameHeight = 132.0f;
	Frame.FrameBorder = 14.0f;
	Frame.BoardThickness = 5.0f;
	Frame.PostFloorLocalZ = -165.0f;

	PerspectivePhotoMath::FFragmentGeometryParams Frag;
	Frag.UMin = 0.0f;
	Frag.VMin = 0.0f;
	Frag.UMax = 0.45f;
	Frag.VMax = 1.0f;
	Frag.Depth = 160.0f;
	Frag.bGeneratePost = true;

	const PerspectivePhotoMath::FFragmentMeshPair Pair = PerspectivePhotoMath::BuildFragmentMeshPair(Frag, Frame);
	const FStaticMeshData& PicMesh = Pair.PictureMesh;
	const FStaticMeshData& FrmMesh = Pair.FrameMesh;
	FString Error;
	Check(PicMesh.Validate(Error), "Generated picture mesh must pass FStaticMeshData::Validate");
	Check(FrmMesh.Validate(Error), "Generated hollow frame mesh must pass FStaticMeshData::Validate");
	Check(PicMesh.Sections.Num() == 2 && PicMesh.MaterialSlots.Num() == 2,
		"Picture mesh must have 2 sections (Picture + WoodBack) and 2 material slots");
	Check(FrmMesh.Sections.Num() == 1 && FrmMesh.MaterialSlots.Num() == 1,
		"Hollow frame mesh must have 1 section (WoodFrame) and 1 material slot");

	// 첫 4개 정점은 사진 정면 쿼드 (TL, TR, BR, BL)
	Check(PicMesh.Vertices.Num() >= 4, "Picture mesh must contain picture quad vertices");
	Check(NearlyEqual(PicMesh.Vertices[0].UV.X, 0.0f) && NearlyEqual(PicMesh.Vertices[0].UV.Y, 0.0f), "TL UV matches (UMin, VMin)");
	Check(NearlyEqual(PicMesh.Vertices[1].UV.X, 0.45f) && NearlyEqual(PicMesh.Vertices[1].UV.Y, 0.0f), "TR UV matches (UMax, VMin)");
	Check(NearlyEqual(PicMesh.Vertices[2].UV.X, 0.45f) && NearlyEqual(PicMesh.Vertices[2].UV.Y, 1.0f), "BR UV matches (UMax, VMax)");
	Check(NearlyEqual(PicMesh.Vertices[3].UV.X, 0.0f) && NearlyEqual(PicMesh.Vertices[3].UV.Y, 1.0f), "BL UV matches (UMin, VMax)");

	// 정면 쿼드 와인딩 외적이 -X(카메라 방향)를 향해야 함 (D3D11 LH CW)
	const FVector Edge1 = PicMesh.Vertices[1].Position - PicMesh.Vertices[0].Position;
	const FVector Edge2 = PicMesh.Vertices[2].Position - PicMesh.Vertices[0].Position;
	const FVector WindingNormal = FVector::Cross(Edge1, Edge2).GetSafeNormal();
	Check(NearlyEqual(WindingNormal.X, -1.0f) && NearlyEqual(WindingNormal.Y, 0.0f) && NearlyEqual(WindingNormal.Z, 0.0f),
		"Picture quad winding normal must face -X toward viewpoint");

	// 속이 빈 액자 프레임 메시의 지지대가 바닥 Z까지 내려오는지 확인
	Check(NearlyEqual(FrmMesh.AABB.Min.Z, Frame.PostFloorLocalZ, 1e-2f),
		"Hollow frame support post must reach PostFloorLocalZ");

	// 속이 빈 액자 프레임의 어떤 정점도 사진 내부 개구부 안쪽에 있지 않아야 함
	const float PicY0 = PicMesh.Vertices[0].Position.Y;
	const float PicY1 = PicMesh.Vertices[1].Position.Y;
	const float PicZ0 = PicMesh.Vertices[2].Position.Z;
	const float PicZ1 = PicMesh.Vertices[0].Position.Z;
	bool bFrameIsHollow = true;
	for (const FVertex& V : FrmMesh.Vertices)
	{
		if (V.Position.Y > PicY0 + 1e-2f && V.Position.Y < PicY1 - 1e-2f &&
			V.Position.Z > PicZ0 + 1e-2f && V.Position.Z < PicZ1 - 1e-2f)
		{
			bFrameIsHollow = false;
			break;
		}
	}
	Check(bFrameIsHollow, "Hollow frame mesh must not obstruct picture interior");
}

void TestAlignmentChecks()
{
	const FTransform Target(FRotator(0.0f, 180.0f, 0.0f).Quaternion(), FVector(100.0f, 50.0f, 165.0f), FVector(1, 1, 1));
	const FVector TargetFwd = Target.Rotation.GetForwardVector();

	Check(PerspectivePhotoMath::IsViewAligned(FVector(120.0f, 60.0f, 175.0f), TargetFwd, Target, 45.0f, 35.0f, 6.0f),
		"Point within horizontal/vertical/angle tolerance must align");

	Check(!PerspectivePhotoMath::IsViewAligned(FVector(160.0f, 50.0f, 165.0f), TargetFwd, Target, 45.0f, 35.0f, 6.0f),
		"Point outside horizontal tolerance must not align");

	Check(!PerspectivePhotoMath::IsViewAligned(FVector(100.0f, 50.0f, 210.0f), TargetFwd, Target, 45.0f, 35.0f, 6.0f),
		"Point outside vertical tolerance must not align");

	// +-180도 경계 근처에서 4도 회전은 통과, 10도 회전은 실패해야 함
	const FVector SmallYawOffset = FRotator(0.0f, -176.0f, 0.0f).Quaternion().GetForwardVector();
	const FVector LargeYawOffset = FRotator(0.0f, -170.0f, 0.0f).Quaternion().GetForwardVector();
	Check(PerspectivePhotoMath::IsViewAligned(FVector(100.0f, 50.0f, 165.0f), SmallYawOffset, Target, 45.0f, 35.0f, 6.0f),
		"4 deg yaw wrap across +/-180 must align within 6 deg tolerance");
	Check(!PerspectivePhotoMath::IsViewAligned(FVector(100.0f, 50.0f, 165.0f), LargeYawOffset, Target, 45.0f, 35.0f, 6.0f),
		"10 deg yaw offset must not align within 6 deg tolerance");
}

void TestCaptureFovMatchesFrameUVs()
{
	const float FrameDistance = 220.0f;
	const float FrameWidth = 240.0f;
	const float FrameHeight = 200.0f;

	const float FovDeg = PerspectivePhotoMath::ComputeVerticalFovDeg(FrameDistance, FrameHeight);
	const float Aspect = FrameWidth / FrameHeight;
	const float HalfFov = FMath::DegreesToRadians(FovDeg) * 0.5f;
	const float YScale = 1.0f / std::tan(HalfFov);
	const float XScale = YScale / Aspect;
	const float NearClip = 10.0f;
	const float FarClip = 100000.0f;
	const float ZScale = FarClip / (FarClip - NearClip);
	const float ZOffset = -NearClip * FarClip / (FarClip - NearClip);

	// FMinimalViewInfo::CalculateProjectionMatrix()와 동일한 행 벡터 투영 행렬
	const FMatrix Proj(
		0.0f, 0.0f, ZScale, 1.0f,
		XScale, 0.0f, 0.0f, 0.0f,
		0.0f, YScale, 0.0f, 0.0f,
		0.0f, 0.0f, ZOffset, 0.0f);

	const float TestUVs[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.45f, 0.52f}, {1.0f, 1.0f}};
	const float TestDepths[3] = {150.0f, 215.0f, 280.0f};
	for (float Depth : TestDepths)
	{
		for (const auto& UV : TestUVs)
		{
			const FVector P = PerspectivePhotoMath::ProjectFramePoint(UV[0], UV[1], Depth, FrameDistance, FrameWidth, FrameHeight);
			const FVector4 Clip = FVector4(P.X, P.Y, P.Z, 1.0f) * Proj;
			const float NdcX = Clip.X / Clip.W;
			const float NdcY = Clip.Y / Clip.W;
			const float ExpectedU = 0.5f + 0.5f * NdcX;
			const float ExpectedV = 0.5f - 0.5f * NdcY;
			Check(NearlyEqual(ExpectedU, UV[0], 1e-4f) && NearlyEqual(ExpectedV, UV[1], 1e-4f),
				"Captured viewpoint projection must map every fragment UV to the exact same screen pixel");
		}
	}
}

void TestCutFrustumVolume()
{
	const FFrustumPlanes Vol = PerspectivePhotoMath::BuildLocalCutVolume(200.0f, 200.0f, 100.0f, 50.0f, 800.0f);
	// x = 200에서 프레임 범위는 y in [-100, 100], z in [-50, 50]
	Check(PointInsideFrustum(FVector(200.0f, 0.0f, 0.0f), Vol), "Center at frame distance is inside frustum");
	Check(PointInsideFrustum(FVector(400.0f, 180.0f, -80.0f), Vol), "Expanded point at 2x distance is inside frustum");
	Check(!PointInsideFrustum(FVector(200.0f, 115.0f, 0.0f), Vol), "Point outside right plane is excluded");
	Check(!PointInsideFrustum(FVector(200.0f, 0.0f, 60.0f), Vol), "Point outside top plane is excluded");
	Check(!PointInsideFrustum(FVector(40.0f, 0.0f, 0.0f), Vol), "Point closer than CutNearDepth is excluded");
	Check(!PointInsideFrustum(FVector(850.0f, 0.0f, 0.0f), Vol), "Point beyond CutFarDepth is excluded");
}
}

int main()
{
	TestPerspectiveRayInvariance();
	TestFragmentMeshValidationAndUVs();
	TestAlignmentChecks();
	TestCaptureFovMatchesFrameUVs();
	TestCutFrustumVolume();

	if (Failures > 0)
	{
		std::fprintf(stderr, "%d test(s) failed.\n", Failures);
		return 1;
	}
	std::printf("All PerspectivePhotoMath tests passed.\n");
	return 0;
}
