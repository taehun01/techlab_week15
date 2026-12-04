#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PerspectivePhotoMath.h"

#include <algorithm>
#include <cmath>

namespace PerspectivePhotoMath
{
namespace
{
constexpr float PictureBackInset = 0.05f;
constexpr float EdgeTouchTolerance = 0.001f;

void AppendQuad(FStaticMeshData& Data, const FVector& A, const FVector& B, const FVector& C, const FVector& D,
	const FVector& Normal, const FVector2& UVA, const FVector2& UVB, const FVector2& UVC, const FVector2& UVD)
{
	const uint32 Base = static_cast<uint32>(Data.Vertices.Num());
	const FVector Positions[4] = {A, B, C, D};
	const FVector2 UVs[4] = {UVA, UVB, UVC, UVD};
	for (int32 i = 0; i < 4; ++i)
	{
		FVertex V;
		V.Position = Positions[i];
		V.Normal = Normal;
		V.UV = UVs[i];
		V.Color = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
		Data.Vertices.Add(V);
	}
	Data.Indices.Add(Base + 0);
	Data.Indices.Add(Base + 1);
	Data.Indices.Add(Base + 2);
	Data.Indices.Add(Base + 0);
	Data.Indices.Add(Base + 2);
	Data.Indices.Add(Base + 3);
}

void AppendBox(FStaticMeshData& Data, float X0, float X1, float Y0, float Y1, float Z0, float Z1)
{
	if (X1 <= X0 + KINDA_SMALL_NUMBER || Y1 <= Y0 + KINDA_SMALL_NUMBER || Z1 <= Z0 + KINDA_SMALL_NUMBER)
		return;

	const FVector2 UV0(0.0f, 0.0f);
	const FVector2 UV1(1.0f, 0.0f);
	const FVector2 UV2(1.0f, 1.0f);
	const FVector2 UV3(0.0f, 1.0f);

	// Front (-X)
	AppendQuad(Data, FVector(X0, Y0, Z1), FVector(X0, Y1, Z1), FVector(X0, Y1, Z0), FVector(X0, Y0, Z0),
		FVector(-1.0f, 0.0f, 0.0f), UV0, UV1, UV2, UV3);
	// Back (+X)
	AppendQuad(Data, FVector(X1, Y1, Z1), FVector(X1, Y0, Z1), FVector(X1, Y0, Z0), FVector(X1, Y1, Z0),
		FVector(1.0f, 0.0f, 0.0f), UV0, UV1, UV2, UV3);
	// Left (-Y)
	AppendQuad(Data, FVector(X1, Y0, Z1), FVector(X0, Y0, Z1), FVector(X0, Y0, Z0), FVector(X1, Y0, Z0),
		FVector(0.0f, -1.0f, 0.0f), UV0, UV1, UV2, UV3);
	// Right (+Y)
	AppendQuad(Data, FVector(X0, Y1, Z1), FVector(X1, Y1, Z1), FVector(X1, Y1, Z0), FVector(X0, Y1, Z0),
		FVector(0.0f, 1.0f, 0.0f), UV0, UV1, UV2, UV3);
	// Top (+Z)
	AppendQuad(Data, FVector(X1, Y0, Z1), FVector(X1, Y1, Z1), FVector(X0, Y1, Z1), FVector(X0, Y0, Z1),
		FVector(0.0f, 0.0f, 1.0f), UV0, UV1, UV2, UV3);
	// Bottom (-Z)
	AppendQuad(Data, FVector(X0, Y0, Z0), FVector(X0, Y1, Z0), FVector(X1, Y1, Z0), FVector(X1, Y0, Z0),
		FVector(0.0f, 0.0f, -1.0f), UV0, UV1, UV2, UV3);
}

void ComputeBounds(FStaticMeshData& Data)
{
	if (Data.Vertices.IsEmpty())
		return;

	FVector MinP = Data.Vertices[0].Position;
	FVector MaxP = Data.Vertices[0].Position;
	for (const FVertex& V : Data.Vertices)
	{
		MinP.X = std::min(MinP.X, V.Position.X);
		MinP.Y = std::min(MinP.Y, V.Position.Y);
		MinP.Z = std::min(MinP.Z, V.Position.Z);
		MaxP.X = std::max(MaxP.X, V.Position.X);
		MaxP.Y = std::max(MaxP.Y, V.Position.Y);
		MaxP.Z = std::max(MaxP.Z, V.Position.Z);
	}
	Data.AABB = FBox(MinP, MaxP);
}
}

float ComputeVerticalFovDeg(float FrameDistance, float FrameHeight)
{
	const float SafeDist = std::max(FrameDistance, 1.0f);
	const float SafeHeight = std::max(FrameHeight, 1.0f);
	return FMath::RadiansToDegrees(2.0f * std::atan((SafeHeight * 0.5f) / SafeDist));
}

FVector ProjectFramePoint(float U, float V, float Depth, float FrameDistance, float FrameWidth, float FrameHeight)
{
	const float SafeDist = std::max(FrameDistance, 1.0f);
	const float Scale = Depth / SafeDist;
	const float Y = (U - 0.5f) * FrameWidth * Scale;
	const float Z = (0.5f - V) * FrameHeight * Scale;
	return FVector(Depth, Y, Z);
}

FFragmentMeshPair BuildFragmentMeshPair(const FFragmentGeometryParams& Fragment, const FFrameParams& Frame)
{
	FFragmentMeshPair Pair;

	const float U0 = std::clamp(Fragment.UMin, 0.0f, 1.0f);
	const float U1 = std::clamp(Fragment.UMax, 0.0f, 1.0f);
	const float V0 = std::clamp(Fragment.VMin, 0.0f, 1.0f);
	const float V1 = std::clamp(Fragment.VMax, 0.0f, 1.0f);
	if (U1 <= U0 + KINDA_SMALL_NUMBER || V1 <= V0 + KINDA_SMALL_NUMBER ||
		Fragment.Depth <= KINDA_SMALL_NUMBER || Frame.FrameDistance <= KINDA_SMALL_NUMBER ||
		Frame.FrameWidth <= KINDA_SMALL_NUMBER || Frame.FrameHeight <= KINDA_SMALL_NUMBER)
	{
		return Pair;
	}

	const float BoardX0 = Fragment.Depth;
	const float BoardX1 = BoardX0 + std::max(Frame.BoardThickness, 0.5f);
	const float Scale = BoardX0 / Frame.FrameDistance;
	const float Border = std::max(Frame.FrameBorder, 0.0f) * Scale;

	const FVector PicTL = ProjectFramePoint(U0, V0, BoardX0, Frame.FrameDistance, Frame.FrameWidth, Frame.FrameHeight);
	const FVector PicTR = ProjectFramePoint(U1, V0, BoardX0, Frame.FrameDistance, Frame.FrameWidth, Frame.FrameHeight);
	const FVector PicBR = ProjectFramePoint(U1, V1, BoardX0, Frame.FrameDistance, Frame.FrameWidth, Frame.FrameHeight);
	const FVector PicBL = ProjectFramePoint(U0, V1, BoardX0, Frame.FrameDistance, Frame.FrameWidth, Frame.FrameHeight);

	const float PicY0 = PicTL.Y;
	const float PicY1 = PicTR.Y;
	const float PicZ0 = PicBR.Z;
	const float PicZ1 = PicTL.Z;

	// ---- 1. PictureMesh (실체화 시 숨겨지는 내부 사진 면 + 뒷판) ----
	{
		FStaticMeshData& Pic = Pair.PictureMesh;
		// Slot 0: 사진 정면 쿼드 (정확한 Depth 평면, -X 법선)
		AppendQuad(Pic, PicTL, PicTR, PicBR, PicBL, FVector(-1.0f, 0.0f, 0.0f),
			FVector2(U0, V0), FVector2(U1, V0), FVector2(U1, V1), FVector2(U0, V1));

		FStaticMeshSection PicSection;
		PicSection.StartIndex = 0;
		PicSection.IndexCount = static_cast<uint32>(Pic.Indices.Num());
		PicSection.MaterialSlotIndex = 0;
		Pic.Sections.Add(PicSection);

		// Slot 1: 실체화 전 옆/뒤에서 봤을 때 속이 비치지 않게 사진 뒤를 막는 얇은 나무 커버
		const uint32 BackStart = static_cast<uint32>(Pic.Indices.Num());
		const float BackX0 = BoardX0 + PictureBackInset;
		const FVector2 UV0(0.0f, 0.0f), UV1(1.0f, 0.0f), UV2(1.0f, 1.0f), UV3(0.0f, 1.0f);
		// Back (+X)
		AppendQuad(Pic, FVector(BoardX1, PicY1, PicZ1), FVector(BoardX1, PicY0, PicZ1),
			FVector(BoardX1, PicY0, PicZ0), FVector(BoardX1, PicY1, PicZ0), FVector(1.0f, 0.0f, 0.0f), UV0, UV1, UV2, UV3);
		// Left (-Y)
		AppendQuad(Pic, FVector(BoardX1, PicY0, PicZ1), FVector(BackX0, PicY0, PicZ1),
			FVector(BackX0, PicY0, PicZ0), FVector(BoardX1, PicY0, PicZ0), FVector(0.0f, -1.0f, 0.0f), UV0, UV1, UV2, UV3);
		// Right (+Y)
		AppendQuad(Pic, FVector(BackX0, PicY1, PicZ1), FVector(BoardX1, PicY1, PicZ1),
			FVector(BoardX1, PicY1, PicZ0), FVector(BackX0, PicY1, PicZ0), FVector(0.0f, 1.0f, 0.0f), UV0, UV1, UV2, UV3);
		// Top (+Z)
		AppendQuad(Pic, FVector(BoardX1, PicY0, PicZ1), FVector(BoardX1, PicY1, PicZ1),
			FVector(BackX0, PicY1, PicZ1), FVector(BackX0, PicY0, PicZ1), FVector(0.0f, 0.0f, 1.0f), UV0, UV1, UV2, UV3);
		// Bottom (-Z)
		AppendQuad(Pic, FVector(BackX0, PicY0, PicZ0), FVector(BackX0, PicY1, PicZ0),
			FVector(BoardX1, PicY1, PicZ0), FVector(BoardX1, PicY0, PicZ0), FVector(0.0f, 0.0f, -1.0f), UV0, UV1, UV2, UV3);

		FStaticMeshSection BackSection;
		BackSection.StartIndex = BackStart;
		BackSection.IndexCount = static_cast<uint32>(Pic.Indices.Num()) - BackStart;
		BackSection.MaterialSlotIndex = 1;
		Pic.Sections.Add(BackSection);

		FStaticMaterialSlot PicSlot;
		PicSlot.Name = "Picture";
		PicSlot.BaseColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
		Pic.MaterialSlots.Add(PicSlot);

		FStaticMaterialSlot WoodSlot;
		WoodSlot.Name = "WoodBack";
		WoodSlot.BaseColor = FVector4(0.45f, 0.31f, 0.20f, 1.0f);
		Pic.MaterialSlots.Add(WoodSlot);

		ComputeBounds(Pic);
	}

	// ---- 2. FrameMesh (실체화 후에도 남는 속이 빈 바깥쪽 나무 액자 테두리 + 지지대) ----
	{
		FStaticMeshData& Frm = Pair.FrameMesh;
		const bool bTouchLeft = (U0 <= EdgeTouchTolerance);
		const bool bTouchRight = (U1 >= 1.0f - EdgeTouchTolerance);
		const bool bTouchTop = (V0 <= EdgeTouchTolerance);
		const bool bTouchBottom = (V1 >= 1.0f - EdgeTouchTolerance);

		const float BoxY0 = PicY0 - (bTouchLeft ? Border : 0.0f);
		const float BoxY1 = PicY1 + (bTouchRight ? Border : 0.0f);
		const float BoxZ0 = PicZ0 - (bTouchBottom ? Border : 0.0f);
		const float BoxZ1 = PicZ1 + (bTouchTop ? Border : 0.0f);

		// 사진 내부 [PicY0, PicY1] x [PicZ0, PicZ1]는 완전히 비워두고 바깥 테두리 막대만 배치한다
		if (bTouchLeft && Border > KINDA_SMALL_NUMBER)
			AppendBox(Frm, BoardX0, BoardX1, BoxY0, PicY0, BoxZ0, BoxZ1);
		if (bTouchRight && Border > KINDA_SMALL_NUMBER)
			AppendBox(Frm, BoardX0, BoardX1, PicY1, BoxY1, BoxZ0, BoxZ1);
		if (bTouchTop && Border > KINDA_SMALL_NUMBER)
			AppendBox(Frm, BoardX0, BoardX1, PicY0, PicY1, PicZ1, BoxZ1);
		if (bTouchBottom && Border > KINDA_SMALL_NUMBER)
			AppendBox(Frm, BoardX0, BoardX1, PicY0, PicY1, BoxZ0, PicZ0);

		if (Fragment.bGeneratePost && BoxZ0 > Frame.PostFloorLocalZ + 1.0f)
		{
			const float HalfPost = std::max(Frame.PostWidth, 2.0f) * 0.5f * Scale;
			const float MidY = (BoxY0 + BoxY1) * 0.5f;
			const float PostY0 = std::max(BoxY0, MidY - HalfPost);
			const float PostY1 = std::min(BoxY1, MidY + HalfPost);
			if (PostY1 > PostY0 + 0.5f)
				AppendBox(Frm, BoardX0, BoardX1, PostY0, PostY1, Frame.PostFloorLocalZ, BoxZ0);
		}

		if (!Frm.Indices.IsEmpty())
		{
			FStaticMeshSection WoodSection;
			WoodSection.StartIndex = 0;
			WoodSection.IndexCount = static_cast<uint32>(Frm.Indices.Num());
			WoodSection.MaterialSlotIndex = 0;
			Frm.Sections.Add(WoodSection);

			FStaticMaterialSlot WoodSlot;
			WoodSlot.Name = "WoodFrame";
			WoodSlot.BaseColor = FVector4(0.45f, 0.31f, 0.20f, 1.0f);
			Frm.MaterialSlots.Add(WoodSlot);

			ComputeBounds(Frm);
		}
	}

	return Pair;
}

FFrustumPlanes BuildLocalCutVolume(float FrameDistance, float FrameWidth, float FrameHeight,
	float CutNearDepth, float CutFarDepth)
{
	const float D = std::max(FrameDistance, 1.0f);
	const float HalfW = std::max(FrameWidth * 0.5f, 0.5f);
	const float HalfH = std::max(FrameHeight * 0.5f, 0.5f);
	const float NearD = std::max(CutNearDepth, 1.0f);
	const float FarD = std::max(CutFarDepth, NearD + 1.0f);

	FFrustumPlanes Volume{};
	// Left: y >= -(HalfW / D) * x  =>  HalfW * x + D * y >= 0
	Volume.Planes[0] = {FVector(HalfW, D, 0.0f).GetSafeNormal(), 0.0f};
	// Right: y <= +(HalfW / D) * x =>  HalfW * x - D * y >= 0
	Volume.Planes[1] = {FVector(HalfW, -D, 0.0f).GetSafeNormal(), 0.0f};
	// Bottom: z >= -(HalfH / D) * x => HalfH * x + D * z >= 0
	Volume.Planes[2] = {FVector(HalfH, 0.0f, D).GetSafeNormal(), 0.0f};
	// Top: z <= +(HalfH / D) * x   => HalfH * x - D * z >= 0
	Volume.Planes[3] = {FVector(HalfH, 0.0f, -D).GetSafeNormal(), 0.0f};
	// Near: x >= NearD
	Volume.Planes[4] = {FVector(1.0f, 0.0f, 0.0f), -NearD};
	// Far: x <= FarD
	Volume.Planes[5] = {FVector(-1.0f, 0.0f, 0.0f), FarD};
	return Volume;
}

bool IsViewAligned(const FVector& EyeLocation, const FVector& EyeForward, const FTransform& TargetViewTransform,
	float HorizontalTolerance, float VerticalTolerance, float AngleToleranceDeg)
{
	const FVector Delta = EyeLocation - TargetViewTransform.Location;
	const float HorizontalDistSq = Delta.X * Delta.X + Delta.Y * Delta.Y;
	if (HorizontalDistSq > HorizontalTolerance * HorizontalTolerance)
		return false;
	if (std::abs(Delta.Z) > VerticalTolerance)
		return false;

	const FVector CamDir = EyeForward.GetSafeNormal();
	const FVector TargetDir = TargetViewTransform.Rotation.GetForwardVector().GetSafeNormal();
	if (CamDir.SizeSquared() <= SMALL_NUMBER || TargetDir.SizeSquared() <= SMALL_NUMBER)
		return false;

	const float CosAngle = std::clamp(FVector::Dot(CamDir, TargetDir), -1.0f, 1.0f);
	const float MinCos = std::cos(FMath::DegreesToRadians(std::clamp(AngleToleranceDeg, 0.0f, 180.0f)));
	return CosAngle >= MinCos;
}
}
