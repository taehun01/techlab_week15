#include "EnginePCH.h"
#include "Gameplay/PhotoCapture/CameraCapture.h"

#include "Collision/HitResult.h"
#include "Collision/Ray.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Render/SceneView.h"

#include <algorithm>
#include <cmath>

namespace
{
	FPlane MakePlane(const FVector& Normal, const FVector& Point)
	{
		FPlane Plane;
		Plane.Normal = Normal.GetSafeNormal();
		Plane.Distance = -(Plane.Normal | Point);
		return Plane;
	}

	// 외적 순서에 기대지 않고, Interior가 앞쪽(>= 0)에 오도록 법선을 맞춘다
	FPlane FaceInterior(FPlane Plane, const FVector& Interior)
	{
		if ((Plane.Normal | Interior) + Plane.Distance < 0.0f)
		{
			Plane.Normal = -Plane.Normal;
			Plane.Distance = -Plane.Distance;
		}
		return Plane;
	}

	bool IsPointInside(const FVector& Point, const FFrustumPlanes& Frustum)
	{
		for (const FPlane& Plane : Frustum.Planes)
			if ((Plane.Normal | Point) + Plane.Distance < 0.0f)
				return false;
		return true;
	}

	FTransform GetWorldTransform(const USceneComponent& Component)
	{
		return FTransform(Component.GetWorldRotation(), Component.GetWorldLocation(), Component.GetWorldScale3D());
	}

	// 컴포넌트가 제외 대상 액터(플레이어 등)에 속하거나 그 액터에 붙어 있으면 true
	bool IsIgnored(const AActor* Owner, const TArray<const AActor*>& IgnoreActors)
	{
		for (const AActor* Ignore : IgnoreActors)
			if (Ignore && Owner == Ignore)
				return true;
		return false;
	}

	void AddBox(UWorld& World, const FBox& Box, const FVector4& Color)
	{
		const FVector& A = Box.Min;
		const FVector& B = Box.Max;
		const FVector P[8] = {
			FVector(A.X, A.Y, A.Z), FVector(B.X, A.Y, A.Z), FVector(B.X, B.Y, A.Z), FVector(A.X, B.Y, A.Z),
			FVector(A.X, A.Y, B.Z), FVector(B.X, A.Y, B.Z), FVector(B.X, B.Y, B.Z), FVector(A.X, B.Y, B.Z)};
		for (int32 i = 0; i < 4; ++i)
		{
			World.AddDebugLine(P[i], P[(i + 1) % 4], Color);
			World.AddDebugLine(P[i + 4], P[(i + 1) % 4 + 4], Color);
			World.AddDebugLine(P[i], P[i + 4], Color);
		}
	}
}

const char* ToString(EPhotoCaptureState State)
{
	switch (State)
	{
	case EPhotoCaptureState::Inside: return "Inside";
	case EPhotoCaptureState::Partial: return "Partial";
	default: return "Outside";
	}
}

namespace CameraCapture
{
	FCaptureCameraState BuildCameraState(const FSceneView& View, const FPhotoFrame& Frame, float PhotoNear, float PhotoFar)
	{
		FCaptureCameraState Camera;
		Camera.Location = View.ViewLocation;
		Camera.Rotation = View.ViewRotation;
		Camera.Forward = View.ViewForward.GetSafeNormal();
		Camera.ViewProjection = View.ViewProjectionMatrix;
		Camera.PhotoNear = std::max(PhotoNear, 1.0f);
		Camera.PhotoFar = std::max(PhotoFar, Camera.PhotoNear + 1.0f);

		// 사진 프레임 꼭짓점 픽셀 → NDC (화면 Y는 아래로, NDC Y는 위로)
		const float ScreenW = std::max(View.ViewRect.Width, 1.0f);
		const float ScreenH = std::max(View.ViewRect.Height, 1.0f);
		const float PixelX[4] = {float(Frame.X), float(Frame.X + Frame.Width), float(Frame.X + Frame.Width), float(Frame.X)};
		const float PixelY[4] = {float(Frame.Y), float(Frame.Y), float(Frame.Y + Frame.Height), float(Frame.Y + Frame.Height)};

		const FMatrix InvViewProjection = View.ViewProjectionMatrix.Inverse();
		FVector Directions[4];
		for (int32 i = 0; i < 4; ++i)
		{
			const float NdcX = 2.0f * PixelX[i] / ScreenW - 1.0f;
			const float NdcY = 1.0f - 2.0f * PixelY[i] / ScreenH;
			Camera.FrameNdc[i] = FVector2(NdcX, NdcY);

			// VP 역행렬로 월드의 한 점을 얻고, 카메라에서 그 점으로 가는 방향만 쓴다.
			// 프로젝션의 Near/Far 대신 사진용 Near/Far를 쓰기 위해서다
			const FVector4 Point = InvViewProjection.TransformFVector4(FVector4(NdcX, NdcY, 0.5f, 1.0f));
			const FVector World = FVector(Point.X, Point.Y, Point.Z) * (1.0f / Point.W);
			Directions[i] = (World - Camera.Location).GetSafeNormal();
		}

		// 전방 축 기준 깊이가 Near/Far가 되도록 늘린다. 그래야 Near·Far 면이 평평하다
		for (int32 i = 0; i < 4; ++i)
		{
			const float Along = std::max(Directions[i] | Camera.Forward, 1e-4f);
			Camera.Corners[i] = Camera.Location + Directions[i] * (Camera.PhotoNear / Along);
			Camera.Corners[i + 4] = Camera.Location + Directions[i] * (Camera.PhotoFar / Along);
		}

		FVector Interior(0.0f, 0.0f, 0.0f);
		for (const FVector& Corner : Camera.Corners)
			Interior = Interior + Corner;
		Interior = Interior * (1.0f / 8.0f);

		Camera.Planes.Planes[0] = FaceInterior(MakePlane(Camera.Forward, Camera.Corners[0]), Interior);  // Near
		Camera.Planes.Planes[1] = FaceInterior(MakePlane(Camera.Forward, Camera.Corners[4]), Interior);  // Far
		// 옆면은 카메라 위치와 이웃한 두 꼭짓점 방향을 지난다: Top(0-1), Right(1-2), Bottom(2-3), Left(3-0)
		for (int32 i = 0; i < 4; ++i)
		{
			const FVector Normal = Directions[i] ^ Directions[(i + 1) % 4];
			Camera.Planes.Planes[2 + i] = FaceInterior(MakePlane(Normal, Camera.Location), Interior);
		}
		return Camera;
	}

	EPhotoCaptureState Classify(const FBox& WorldBounds, const FCaptureCameraState& Camera, bool bSlice)
	{
		if (!bSlice)
		{
			const FVector Center = (WorldBounds.Min + WorldBounds.Max) * 0.5f;
			return IsPointInside(Center, Camera.Planes) ? EPhotoCaptureState::Inside : EPhotoCaptureState::Outside;
		}

		uint32 PlaneMask = FrustumAllPlanesMask;
		switch (ClassifyBoxInFrustum(WorldBounds, Camera.Planes, PlaneMask))
		{
		case EFrustumTest::Inside: return EPhotoCaptureState::Inside;
		case EFrustumTest::Intersect: return EPhotoCaptureState::Partial;
		default: return EPhotoCaptureState::Outside;
		}
	}

	bool IsPointInPhoto(const FCaptureCameraState& Camera, const FVector& Point)
	{
		return IsPointInside(Point, Camera.Planes);
	}

	UPrimitiveComponent* TracePhotoRay(UWorld& World, const FCaptureCameraState& Camera, const FVector& Point)
	{
		const FVector Direction = (Point - Camera.Location).GetSafeNormal();
		const float Along = Direction | Camera.Forward;
		if (Along <= 0.0f)
			return nullptr;
		// Near 면에서 출발해 Far 면까지만 본다. 둘 다 전방 축 기준 거리라 방향마다 Ray 길이가 다르다
		const FRay Ray{Camera.Location + Direction * (Camera.PhotoNear / Along), Direction};
		FHitResult Hit;
		if (World.LineTraceSingle(Ray, Hit) && Hit.Distance <= (Camera.PhotoFar - Camera.PhotoNear) / Along)
			return Hit.GetComponent();
		return nullptr;
	}

	TArray<const UPrimitiveComponent*> TraceFrameGrid(UWorld& World, const FCaptureCameraState& Camera, int32 GridSize)
	{
		TArray<const UPrimitiveComponent*> Hits;
		GridSize = std::max(GridSize, 2);
		// Near 면 꼭짓점: 0 왼위, 1 오른위, 2 오른아래, 3 왼아래
		const FVector* Near = Camera.Corners;
		for (int32 Row = 0; Row < GridSize; ++Row)
		{
			const float V = 0.1f + 0.8f * Row / (GridSize - 1);
			const FVector Left = Near[0] + (Near[3] - Near[0]) * V;
			const FVector Right = Near[1] + (Near[2] - Near[1]) * V;
			for (int32 Col = 0; Col < GridSize; ++Col)
			{
				const float U = 0.1f + 0.8f * Col / (GridSize - 1);
				if (UPrimitiveComponent* Hit = TracePhotoRay(World, Camera, Left + (Right - Left) * U))
					Hits.AddUnique(Hit);
			}
		}
		return Hits;
	}

	bool HasVisibleSample(UWorld& World, const FCaptureCameraState& Camera, const UPrimitiveComponent& Component)
	{
		const FBox Bounds = Component.CalcLocalBounds();
		const FVector Center = (Bounds.Min + Bounds.Max) * 0.5f;
		const FVector Extent = (Bounds.Max - Bounds.Min) * 0.45f;
		const FMatrix ToWorld = Component.GetWorldMatrix();
		// 중심·모서리·면 중심 27점. 표면을 스치는 Ray가 빗나가지 않게 45%로 안쪽에 둔다
		for (int32 X = -1; X <= 1; ++X)
			for (int32 Y = -1; Y <= 1; ++Y)
				for (int32 Z = -1; Z <= 1; ++Z)
				{
					const FVector Point = ToWorld.TransformPosition(Center + FVector(X * Extent.X, Y * Extent.Y, Z * Extent.Z));
					if (IsPointInPhoto(Camera, Point) && TracePhotoRay(World, Camera, Point) == &Component)
						return true;
				}
		return false;
	}

	FCameraCapture Capture(UWorld& World, const FCaptureCameraState& Camera, const TArray<const AActor*>& IgnoreActors)
	{
		FCameraCapture Result;
		Result.Camera = Camera;
		const FTransform CameraTransform = Camera.GetCameraTransform();
		// 바닥·벽처럼 표본점이 사진 밖에 있어도 화면에 보이는 큰 물체를 잡는다
		const TArray<const UPrimitiveComponent*> FrameHits = TraceFrameGrid(World, Camera, 5);

		for (ULevel* Level : World.GetLevels())
		{
			if (!Level)
				continue;
			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor || World.IsPendingDestroy(Actor))
					continue;
				const bool bIgnoredActor = IsIgnored(Actor, IgnoreActors);

				for (UActorComponent* Component : Actor->GetComponents())
				{
					const auto* Mesh = Cast<UStaticMeshComponent>(Component);
					if (!Mesh || !Mesh->GetStaticMesh() || Mesh->IsEditorIcon() || !Mesh->IsShown(true))
						continue;
					if (bIgnoredActor || !Mesh->bPhotoCapture)
					{
						++Result.NumIgnored;
						continue;
					}

					const FBox Bounds = Mesh->CalcBounds();
					const EPhotoCaptureState State = Classify(Bounds, Camera, Mesh->bPhotoSlice);
					if (State == EPhotoCaptureState::Outside)
					{
						++Result.NumOutside;
						Result.OutsideBounds.Add(Bounds);
						continue;
					}
					// 카메라이므로 Frustum 안이어도 다른 물체에 완전히 가려진 것은 찍히지 않는다
					if (!FrameHits.Contains(Mesh) && !HasVisibleSample(World, Camera, *Mesh))
					{
						++Result.NumOccluded;
						Result.OccludedBounds.Add(Bounds);
						continue;
					}
					(State == EPhotoCaptureState::Inside ? Result.NumInside : Result.NumPartial)++;

					FCapturedObject& Object = Result.Objects.Emplace_GetRef();
					Object.SourceName = Actor->GetName();
					Object.Mesh = Mesh->GetStaticMesh();
					for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
						Object.Materials.Add(Mesh->GetMaterial(Slot));
					Object.WorldTransform = GetWorldTransform(*Mesh);
					Object.CameraRelativeTransform = Object.WorldTransform.GetRelativeTransform(CameraTransform);
					Object.WorldBounds = Bounds;
					Object.CaptureState = State;
					Object.bSlice = Mesh->bPhotoSlice;
					Object.bSimulatePhysics = Mesh->IsSimulatingPhysics();
				}
			}
		}
		return Result;
	}

	void DrawDebug(UWorld& World, const FCameraCapture& Capture)
	{
		const FCaptureCameraState& Camera = Capture.Camera;
		const FVector4 FrustumColor(0.2f, 0.85f, 1.0f, 1.0f);
		const FVector4 RayColor(0.1f, 0.45f, 0.55f, 1.0f);
		for (int32 i = 0; i < 4; ++i)
		{
			const int32 Next = (i + 1) % 4;
			World.AddDebugLine(Camera.Corners[i], Camera.Corners[Next], FrustumColor);
			World.AddDebugLine(Camera.Corners[i + 4], Camera.Corners[Next + 4], FrustumColor);
			World.AddDebugLine(Camera.Corners[i], Camera.Corners[i + 4], FrustumColor);
			World.AddDebugLine(Camera.Location, Camera.Corners[i], RayColor);
		}

		for (const FCapturedObject& Object : Capture.Objects)
		{
			FVector4 Color(0.2f, 1.0f, 0.3f, 1.0f);                 // 내부
			if (Object.CaptureState == EPhotoCaptureState::Partial)
				Color = FVector4(1.0f, 0.85f, 0.1f, 1.0f);          // 걸침
			else if (!Object.bSlice)
				Color = FVector4(0.75f, 0.35f, 1.0f, 1.0f);         // Slice 꺼진 내부
			AddBox(World, Object.WorldBounds, Color);
		}
		for (const FBox& Bounds : Capture.OccludedBounds)
			AddBox(World, Bounds, FVector4(1.0f, 0.2f, 0.2f, 1.0f));
		for (const FBox& Bounds : Capture.OutsideBounds)
			AddBox(World, Bounds, FVector4(0.45f, 0.45f, 0.45f, 1.0f));
	}

	void LogCapture(const FCameraCapture& Capture)
	{
		KRS_LOG(Info, "[CameraCapture] Inside {} / Partial {} / Occluded {} / Outside {} / Ignored {}  (Near {} Far {})",
			Capture.NumInside, Capture.NumPartial, Capture.NumOccluded, Capture.NumOutside, Capture.NumIgnored,
			Capture.Camera.PhotoNear, Capture.Camera.PhotoFar);
		for (const FCapturedObject& Object : Capture.Objects)
			KRS_LOG(Info, "[CameraCapture]   {} : {}{}{}", Object.SourceName, ToString(Object.CaptureState),
				Object.bSlice ? "" : " (no slice)", Object.bSimulatePhysics ? " (physics)" : "");
	}
}
