#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "Gameplay/PhotoPuzzle/PerspectivePhoto.h"
#include "Gameplay/PhotoPuzzle/PhotoInteraction.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraModifier_Photo.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "Launch/LaunchEngineLoop.h"
#include "Render/Material.h"
#include "Render/RenderCommand.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderer.h"
#include "Render/SceneView.h"
#include "Render/SceneViewTargets.h"
#include "Render/StaticMeshClipping.h"
#include "Render/Texture2D.h"
#include "Script/LuaScriptInstance.h"
#include "UI/TextBlock.h"
#include "UI/UserWidget.h"

#include <cmath>
#include <cstdio>

namespace
{
constexpr float PlacementGrid = 50.0f;
constexpr float CaptureClipTolerance = 0.001f;
constexpr float RewindSampleInterval = 0.05f;
constexpr int32 MaxRewindSamples = 2400;
constexpr float InteractTraceDistance = 350.0f;
constexpr float HeldItemDropDistance = 105.0f;
constexpr float HeldItemLerpSpeed = 18.0f;

// CreatePlane(100)은 XY 평면(UV: +X=오른쪽, +Y=위)이므로 카메라 정면(+X 앞, +Y 오른쪽, +Z 위)을 향하게 세운다
FQuat MakePlaneFacingCameraQuat()
{
	return FQuat::MakeFromAxisAngle(FVector(0.0f, 1.0f, 0.0f), PI * 0.5f) *
		FQuat::MakeFromAxisAngle(FVector(0.0f, 0.0f, 1.0f), PI * 0.5f);
}

FVector GetActorHalfExtent(const AActor& Actor)
{
	if (const auto* Box = Cast<UBoxComponent>(Actor.GetRootComponent()))
		return Box->GetScaledBoxExtent();
	FBox Bounds;
	if (Actor.TryGetActorBounds(Bounds))
	{
		const FVector Half = (Bounds.Max - Bounds.Min) * 0.5f;
		if (Half.X > 1.0f && Half.Y > 1.0f && Half.Z > 1.0f)
			return Half;
	}
	return FVector(22.0f, 22.0f, 22.0f);
}

float LerpAngle(float A, float B, float Alpha)
{
	float Delta = std::fmod(B - A, 360.0f);
	if (Delta > 180.0f) Delta -= 360.0f;
	else if (Delta < -180.0f) Delta += 360.0f;
	return A + Delta * Alpha;
}

struct FPhotoDefinition
{
	const char* ImagePath;
	const char* MeshPath;
	FTransform PlatformInPhoto;
};

const FPhotoDefinition& GetBridgePhoto()
{
	// Built-in Cube and PlatformBox are both 100 cm on each side before scaling.
	static const FPhotoDefinition Photo{
		"Content/PhotoPuzzle/BridgePhoto.png", "Cube",
		FTransform(FRotator(0, 0, 0), FVector(0, 0, -14), FVector(8.9f, 2.0f, 0.3f))};
	return Photo;
}

float Snap(float Value, float Grid)
{
	return std::round(Value / Grid) * Grid;
}

// AngleSnap <= 0 이면 각도를 끊지 않는다
float SnapAngle(float Degrees, float AngleSnap)
{
	return AngleSnap > 0.0f ? Snap(Degrees, AngleSnap) : Degrees;
}

// 사진 조각의 기준 좌표계. 찍을 때와 놓을 때 반드시 같은 함수로 만들어야
// "놓을 월드 행렬 = 조각의 앵커 상대 행렬 x 지금 앵커" 가 찍은 모양 그대로 재현된다
FTransform GetPhotoAnchor(const FVector& Eye, const FRotator& ViewRotation, bool bCaptured, float AngleSnap,
	float RollOffsetDeg = 0.0f, float FloorZ = 0.0f)
{
	// 2D 화면(Y-down)의 시계 방향(+) 회전과 맞추기 위해 3D Roll은 반대 부호로 적용한다
	const FQuat RollQuat = std::abs(RollOffsetDeg) > KINDA_SMALL_NUMBER
		? FRotator(0.0f, 0.0f, -RollOffsetDeg).Quaternion()
		: FQuat::Identity();

	if (!bCaptured)
	{
		// 준비된 사진(다리·계단 방·아치 통로)은 플레이어 발 높이의 바닥에 수평으로, 15도·격자 단위로 놓는다
		const float Yaw = ViewRotation.Yaw;
		const FVector Origin = Eye + FRotator(0, Yaw, 0).Quaternion().GetForwardVector() * 575.0f;
		const float AnchorZ = std::abs(FloorZ) < 10.0f ? 0.0f : Snap(FloorZ, 20.0f);
		return FTransform(FRotator(0, Snap(Yaw, 15.0f), 0).Quaternion() * RollQuat,
			FVector(Snap(Origin.X, PlacementGrid), Snap(Origin.Y, PlacementGrid), AnchorZ));
	}

	// 찍은 사진은 카메라 시점(위치, pitch, yaw, roll) 그대로 따라간다.
	// 위치는 끊지 않는다. 끊으면 같은 시점에서도 사진 전체가 격자만큼 밀린다
	const FRotator Rotation(SnapAngle(ViewRotation.Pitch, AngleSnap), SnapAngle(ViewRotation.Yaw, AngleSnap),
		SnapAngle(ViewRotation.Roll, AngleSnap));
	return FTransform(Rotation.Quaternion() * RollQuat, Eye);
}

FTransform PlaceBox(const FTransform& Piece, const FTransform& Anchor)
{
	return FTransform(Anchor.Rotation * Piece.Rotation,
		Anchor.Location + Anchor.Rotation.RotateVector(Piece.Location), Piece.Scale);
}

FMatrix GetCroppedViewProjection(const FSceneView& View, const FPhotoFrame& Frame)
{
	const float CenterX = Frame.X + 0.5f * Frame.Width - View.ViewRect.X;
	const float CenterY = Frame.Y + 0.5f * Frame.Height - View.ViewRect.Y;
	FMatrix Crop = FMatrix::Identity;
	Crop.M[0][0] = View.ViewRect.Width / Frame.Width;
	Crop.M[1][1] = View.ViewRect.Height / Frame.Height;
	Crop.M[3][0] = (View.ViewRect.Width - 2.0f * CenterX) / Frame.Width;
	Crop.M[3][1] = (2.0f * CenterY - View.ViewRect.Height) / Frame.Height;
	return View.ViewProjectionMatrix * Crop;
}

FPlane ToLocalPlane(const FPlane& Plane, const FMatrix& LocalToWorld)
{
	// Keep signed distances in world units even when the mesh has nonuniform scale.
	const FVector& N = Plane.Normal;
	return {{FVector::Dot(N, LocalToWorld.TransformVector(XAxisVector)),
		FVector::Dot(N, LocalToWorld.TransformVector(YAxisVector)),
		FVector::Dot(N, LocalToWorld.TransformVector(ZAxisVector))},
		FVector::Dot(N, LocalToWorld.TransformPosition(ZeroVector)) + Plane.Distance};
}

FFrustumPlanes ToLocalVolume(const FFrustumPlanes& Volume, const FMatrix& LocalToWorld)
{
	FFrustumPlanes Local;
	for (int32 Index = 0; Index < 6; ++Index)
		Local.Planes[Index] = ToLocalPlane(Volume.Planes[Index], LocalToWorld);
	return Local;
}

// Box 변환(위치·회전·스케일) + 반크기 Extent로 만든 박스를 6평면 볼륨으로 만든다 (안쪽이 양의 반공간)
FFrustumPlanes MakeBoxVolume(const FTransform& Box, const FVector& Extent)
{
	const FVector Half = Extent * Box.Scale.GetAbs();
	const FVector Axes[3] = {Box.Rotation.RotateVector(XAxisVector), Box.Rotation.RotateVector(YAxisVector),
		Box.Rotation.RotateVector(ZAxisVector)};
	const float Halves[3] = {Half.X, Half.Y, Half.Z};
	FFrustumPlanes Volume{};
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		const float Center = FVector::Dot(Axes[Axis], Box.Location);
		Volume.Planes[Axis * 2] = {Axes[Axis], Halves[Axis] - Center};
		Volume.Planes[Axis * 2 + 1] = {-Axes[Axis], Halves[Axis] + Center};
	}
	return Volume;
}

bool VolumeMayIntersectBounds(const FFrustumPlanes& Volume, const UPrimitiveComponent& Component)
{
	uint32 PlaneMask = FrustumAllPlanesMask;
	return ClassifyBoxInFrustum(Component.CalcBounds(), Volume, PlaneMask) != EFrustumTest::Outside;
}

bool VolumeMayIntersectActorMeshes(const FFrustumPlanes& Volume, const AActor& Actor)
{
	for (UActorComponent* Component : Actor.GetComponents())
	{
		const auto* Mesh = Cast<UStaticMeshComponent>(Component);
		if (!Mesh || Mesh->IsEditorIcon() || !Mesh->GetStaticMesh() || !Mesh->IsShown(true))
			continue;
		uint32 PlaneMask = FrustumAllPlanesMask;
		if (ClassifyBoxInFrustum(Mesh->CalcLocalBounds().GetWorldAABB(Mesh->GetWorldMatrix()), Volume, PlaneMask) != EFrustumTest::Outside)
			return true;
	}
	return false;
}

TUniquePtr<UStaticMesh> MakePhotoMesh(UObject* Owner, FStaticMeshData Data,
	const TArray<UMaterial*>& Materials, int32 CutSlot)
{
	auto Vertices = RenderCommand::CreateStaticVertexBuffer(Data.Vertices.GetData(),
		sizeof(FVertex) * static_cast<uint32>(Data.Vertices.Num()), sizeof(FVertex));
	auto Indices = RenderCommand::CreateStaticIndexBuffer(Data.Indices.GetData(), Data.Indices.Num());
	if (!Vertices || !Indices)
		return nullptr;

	TUniquePtr<UStaticMesh> Mesh(NewObject<UStaticMesh>(Owner));
	Mesh->MeshData = std::move(Data);
	Mesh->VertexBuffer = std::move(Vertices);
	Mesh->IndexBuffer = std::move(Indices);
	Mesh->Materials = Materials;
	Mesh->Materials.SetNum(Mesh->MeshData.MaterialSlots.Num());
	if (CutSlot != INDEX_NONE && !Materials.IsEmpty())
		Mesh->Materials[CutSlot] = Materials[0];
	Mesh->RebuildRenderData();
	return Mesh;
}

UMaterial* MakePhotoMaterial(const FVector4& Color, EMaterialBlendMode BlendMode)
{
	const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	if (!Base)
		return nullptr;

	UMaterial* Material = UMaterial::CreateInstance(Base);
	Material->BaseColor = Color;
	Material->BlendMode = BlendMode;
	Material->ShadingModel = EMaterialShadingModel::Unlit;
	Material->SyncLegacyStates();
	return Material;
}

// 촬영 절두체 Far 평면의 배경판(단면 쿼드 1장) 메시를 사진 로컬 공간에서 생성한다.
FStaticMeshData BuildPhotoBackdropMeshData(const FMatrix& PhotoToClip, const FVector& LocalForward, float FarDepth)
{
	FStaticMeshData Data;
	const FMatrix ClipToPhoto = PhotoToClip.Inverse();
	const FVector Forward = LocalForward.GetSafeNormal();
	if (Forward.SizeSquared() <= SMALL_NUMBER || FarDepth <= KINDA_SMALL_NUMBER)
		return Data;

	const FVector2 NdcCorners[4] = {
		FVector2(-1.0f,  1.0f), // TL (0, 0)
		FVector2( 1.0f,  1.0f), // TR (1, 0)
		FVector2( 1.0f, -1.0f), // BR (1, 1)
		FVector2(-1.0f, -1.0f), // BL (0, 1)
	};
	const FVector2 UvCorners[4] = {
		FVector2(0.0f, 0.0f),
		FVector2(1.0f, 0.0f),
		FVector2(1.0f, 1.0f),
		FVector2(0.0f, 1.0f),
	};

	FVector FarPts[4];
	for (int32 i = 0; i < 4; ++i)
	{
		const FVector4 Unproj = ClipToPhoto.TransformFVector4(FVector4(NdcCorners[i].X, NdcCorners[i].Y, 0.5f, 1.0f));
		if (std::abs(Unproj.W) <= KINDA_SMALL_NUMBER)
			return Data;
		const FVector RayPoint(Unproj.X / Unproj.W, Unproj.Y / Unproj.W, Unproj.Z / Unproj.W);
		const float Depth = FVector::Dot(Forward, RayPoint);
		if (Depth <= KINDA_SMALL_NUMBER)
			return Data;
		FarPts[i] = RayPoint * (FarDepth / Depth);
	}

	const FVector Normal = FVector::Cross(FarPts[1] - FarPts[0], FarPts[2] - FarPts[0]).GetSafeNormal();
	for (int32 i = 0; i < 4; ++i)
	{
		FVertex V;
		V.Position = FarPts[i];
		V.Normal = Normal;
		V.UV = UvCorners[i];
		V.Color = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
		Data.Vertices.Add(V);
	}
	// Far 면 (카메라 쪽에서 바라봤을 때 D3D11 CW 와인딩)
	Data.Indices.Add(0); Data.Indices.Add(1); Data.Indices.Add(2);
	Data.Indices.Add(0); Data.Indices.Add(2); Data.Indices.Add(3);

	FStaticMeshSection Section;
	Section.StartIndex = 0;
	Section.IndexCount = static_cast<uint32>(Data.Indices.Num());
	Section.MaterialSlotIndex = 0;
	Data.Sections.Add(Section);

	FStaticMaterialSlot Slot;
	Slot.BaseColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
	Data.MaterialSlots.Add(Slot);

	FVector MinP = Data.Vertices[0].Position;
	FVector MaxP = Data.Vertices[0].Position;
	for (const FVertex& V : Data.Vertices)
	{
		MinP.X = std::min(MinP.X, V.Position.X); MinP.Y = std::min(MinP.Y, V.Position.Y); MinP.Z = std::min(MinP.Z, V.Position.Z);
		MaxP.X = std::max(MaxP.X, V.Position.X); MaxP.Y = std::max(MaxP.Y, V.Position.Y); MaxP.Z = std::max(MaxP.Z, V.Position.Z);
	}
	Data.AABB = FBox(MinP, MaxP);
	return Data;
}

struct FPreparedPhotoChange
{
	APhotoPuzzlePlatform* Target = nullptr;
	TUniquePtr<AActor> NewActor;
	TUniquePtr<UStaticMesh> Mesh;
	UStaticMeshComponent* Replacement = nullptr;
	FTransform RelativeTransform;
	FFrustumPlanes CutPlanes{};
	const FPhotoPuzzlePiece* Piece = nullptr;   // 새로 놓는 조각이면 원본 물리 설정을 적용한다
};

class FPhotoWorldChanges
{
public:
	~FPhotoWorldChanges()
	{
		for (FPreparedPhotoChange& Change : Changes)
			if (Change.Replacement)
				Change.Target->DestroyComponent(Change.Replacement);
	}

	bool PrepareCut(APhotoPuzzlePlatform& Target, const FFrustumPlanes& WorldVolume)
	{
		const UStaticMeshComponent& Source = Target.GetMesh();
		const FFrustumPlanes Local = ToLocalVolume(WorldVolume, Source.GetWorldMatrix());
		FStaticMeshData Result;
		int32 CutSlot = INDEX_NONE;
		const auto Status = SubtractVolumeFromClosedConvexMesh(Source.GetStaticMesh()->GetMeshData(),
			Local.Planes, CaptureClipTolerance, Result, CutSlot);
		if (Status == EMeshSubtractResult::Unchanged)
			return true;
		if (Status != EMeshSubtractResult::Subtracted && Status != EMeshSubtractResult::Removed)
			return false;

		FPreparedPhotoChange& Cut = Changes.Emplace_GetRef();
		Cut.Target = &Target;
		Cut.CutPlanes = Local;
		Cut.RelativeTransform = Source.GetTransform();
		if (Status == EMeshSubtractResult::Removed)
			return true;

		TArray<UMaterial*> Materials;
		for (int32 Slot = 0; Slot < Source.GetNumMaterials(); ++Slot)
			Materials.Add(Source.GetMaterial(Slot));
		Cut.Mesh = MakePhotoMesh(&Target, std::move(Result), Materials, CutSlot);
		if (Cut.Mesh)
			return true;
		// 메시 없는 항목이 남으면 Apply가 통째로 지운 것(Removed)으로 처리하므로 빼낸다
		Changes.Pop();
		return false;
	}

	bool PreparePiece(UWorld& World, const FPhotoPuzzlePiece& Piece, const FTransform& Box)
	{
		FPreparedPhotoChange& Change = Changes.Emplace_GetRef();
		Change.NewActor = World.CreateDeferredActor(APhotoPuzzlePlatform::StaticClass(), NAME_None, &Box);
		Change.Target = Cast<APhotoPuzzlePlatform>(Change.NewActor.get());
		if (!Change.Target)
			return false;
		Change.Target->bPhotoCaptureTarget = Piece.bPhotoCaptureTarget;
		Change.Piece = &Piece;
		Change.RelativeTransform = Piece.MeshInBox;
		Change.Mesh = MakePhotoMesh(Change.Target, Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot);
		return Change.Mesh != nullptr;
	}

	bool Apply(UWorld& World, TArray<TWeakObjectPtr<APhotoPuzzlePlatform>>& CutTargets,
		TArray<TWeakObjectPtr<AActor>>& Spawned)
	{
		for (FPreparedPhotoChange& Change : Changes)
			if (Change.Mesh)
			{
				Change.Replacement = Change.Target->StagePhotoMesh(*Change.Mesh, Change.RelativeTransform);
				if (!Change.Replacement)
					return false;
			}
		for (const FPreparedPhotoChange& Change : Changes)
			if (Change.Replacement && !Change.Replacement->GetBodyInstance().AddToScene())
				return false;

		for (FPreparedPhotoChange& Change : Changes)
		{
			Change.Target->CommitPhotoMesh(Change.Replacement, std::move(Change.Mesh),
				Change.NewActor ? nullptr : &Change.CutPlanes);
			Change.Replacement = nullptr;
			if (Change.NewActor)
			{
				Spawned.Add(Change.Target);
				World.FinishSpawningActor(std::move(Change.NewActor));
				if (Change.Piece)
					Change.Target->ApplyPieceBody(*Change.Piece);
			}
			else
				CutTargets.Add(Change.Target);
		}
		return true;
	}

	int32 Num() const { return Changes.Num(); }

private:
	TArray<FPreparedPhotoChange> Changes;
};
}

struct FPreCapturedPhoto
{
	TArray<FPhotoPuzzlePiece> Pieces;
	FFrustumPlanes PhotoVolume{};
	FMatrix PhotoToClip;
	FStaticMeshData BackdropMesh;
	TSharedPtr<UTexture2D> Texture;
	float Aspect = FPhotoCameraState::FilmAspect;
};

APhotoPickupActor::~APhotoPickupActor() = default;

void APhotoPickupActor::ResetPreCapturedPhoto()
{
	PreCaptured.reset();
	CapturedSceneTexture.reset();
}

void APhotoPickupActor::TickPendingCapture()
{
	if (PendingCaptureFrames > 0 && bCaptureFromScene)
	{
		--PendingCaptureFrames;
		if (PendingCaptureFrames == 0)
			CaptureFromWorld();
	}
}

bool APhotoPickupActor::CaptureFromWorld()
{
	if (!bCaptureFromScene)
		return false;

	UWorld* CurrentWorld = GetWorld();
	if (!CurrentWorld || !GEngine)
		return false;

	FRenderer* Renderer = GEngine->GetEngineLoop().GetRenderer();
	if (!Renderer)
		return false;

	constexpr uint32 RenderW = 1280;
	constexpr uint32 RenderH = 720;
	constexpr float ScreenAspect = static_cast<float>(RenderW) / static_cast<float>(RenderH);

	CurrentWorld->GetScene().UpdateAllTransforms();

	FMinimalViewInfo POV;
	POV.Location = CaptureLocation;
	POV.Rotation = CaptureRotation;
	POV.FOV = std::clamp(CaptureFOV, 20.0f, 120.0f);
	POV.AspectRatio = ScreenAspect;
	POV.NearClip = 10.0f;
	POV.FarClip = 100000.0f;
	POV.bIsOrthogonal = false;

	FSceneView SceneView;
	SceneView.ViewIndex = 0;
	SceneView.bGameView = true;
	SceneView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(RenderW), static_cast<float>(RenderH)};
	SceneView.ViewLocation = POV.Location;
	SceneView.ViewRotation = POV.Rotation;
	SceneView.ViewForward = POV.Rotation.Quaternion().GetForwardVector();
	SceneView.ViewMatrix = POV.CalculateViewMatrix();
	SceneView.ProjectionMatrix = POV.CalculateProjectionMatrix();
	SceneView.ViewProjectionMatrix = SceneView.ViewMatrix * SceneView.ProjectionMatrix;
	SceneView.FieldOfView = POV.FOV;
	SceneView.AspectRatio = ScreenAspect;
	SceneView.NearClip = POV.NearClip;
	SceneView.FarClip = POV.FarClip;
	SceneView.bIsPerspective = true;
	SceneView.bIsWireframe = false;
	SceneView.Frustum = ExtractFrustumPlanes(SceneView.ViewProjectionMatrix);
	SceneView.FrustumCorners = GenerateFrustumCorners(SceneView.ViewProjectionMatrix.Inverse());

	FSceneRenderOptions Options{};
	if (FWorldContext* Context = GEngine->GetWorldContextFromWorld(CurrentWorld); Context && Context->GameViewport)
		Options = Context->GameViewport->EngineShowFlags;
	Options.ExposureCompensation = 0.0f;
	Options.bGammaCorrection = true;
	Options.DisplayGamma = 2.2f;
	Options.ShowFlags.EyeAdaptation = false;
	Options.ShowFlags.Vignette = false;
	Options.ShowFlags.CameraOverlay = false;
	Options.ShowFlags.DepthOfField = false;
	Options.ShowFlags.LensFlares = false;
	Options.ShowFlags.Grid = false;
	Options.ShowFlags.Bounds = false;
	Options.ShowFlags.PhysicsBodies = false;

	FSceneViewTargets TempTargets;
	FSceneRenderData TempRenderData;
	if (!TempTargets.Resize(RenderW, RenderH))
		return false;

	FSceneRenderer SceneRenderer(CurrentWorld, SceneView, TempRenderData);
	SceneRenderer.InitViews(Renderer, Options);
	if (!SceneRenderer.Render(Renderer, TempTargets, Options))
		return false;

	FTexture2D* RenderedColor = TempTargets.GetFrontSceneColor();
	if (!RenderedColor)
		return false;

	UTexture2D* CapturedTexRaw = nullptr;
	FPhotoFrame CapturedFrame{};
	FPhotoCapture Capturer;
	Capturer.Request(FPhotoCameraState::FrameHeightOnScreen, FPhotoCameraState::FilmAspect,
		[&](UTexture2D* Tex, const FSceneView&, const FPhotoFrame& Frame)
		{
			CapturedTexRaw = Tex;
			CapturedFrame = Frame;
		});
	Capturer.ExecutePending(RenderedColor, SceneView);
	if (!CapturedTexRaw || CapturedFrame.Width == 0 || CapturedFrame.Height == 0)
		return false;

	TSharedPtr<UTexture2D> NewTexture(CapturedTexRaw);
	const float FarDepth = std::min(CaptureMaxDepth, SceneView.FarClip);
	const FTransform Anchor = GetPhotoAnchor(SceneView.ViewLocation, SceneView.ViewRotation, true, 0.0f);
	const FMatrix AnchorMatrix = Anchor.GetLocalMatrix();
	const FMatrix WorldToAnchor = AnchorMatrix.Inverse();
	const FMatrix CroppedViewProjection = GetCroppedViewProjection(SceneView, CapturedFrame);
	FFrustumPlanes Volume = ExtractFrustumPlanes(CroppedViewProjection);
	const float EyeDepth = FVector::Dot(SceneView.ViewForward, SceneView.ViewLocation);
	Volume.Planes[4] = {SceneView.ViewForward, -EyeDepth - SceneView.NearClip};
	Volume.Planes[5] = {-SceneView.ViewForward, EyeDepth + FarDepth};

	auto Data = std::make_shared<FPreCapturedPhoto>();
	for (ULevel* Level : CurrentWorld->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			auto* Platform = Cast<APhotoPuzzlePlatform>(Actor);
			if (!Platform || CurrentWorld->IsPendingDestroy(Platform) || !Platform->bPhotoCaptureTarget ||
				!PhotoProtection::CanCapture(Platform) || Platform->HasPhotoCut())
				continue;

			const UStaticMeshComponent& Mesh = Platform->GetMesh();
			const UBoxComponent& PlatformBox = Platform->GetBox();
			UStaticMesh* Source = Mesh.GetStaticMesh();
			if (!Source || !Mesh.IsShown(true))
				continue;

			const FMatrix MeshToWorld = Mesh.GetWorldMatrix();
			const float Determinant = MeshToWorld.Determinant();
			if (Determinant == 0.0f || !std::isfinite(Determinant))
				continue;
			uint32 PlaneMask = FrustumAllPlanesMask;
			if (ClassifyBoxInFrustum(Mesh.CalcLocalBounds().GetWorldAABB(MeshToWorld), Volume, PlaneMask) == EFrustumTest::Outside)
				continue;

			const FFrustumPlanes Local = ToLocalVolume(Volume, MeshToWorld);
			FPhotoPuzzlePiece Piece;
			if (ClipClosedConvexMesh(Source->GetMeshData(), Local.Planes, CaptureClipTolerance,
				Piece.CapturedMesh, Piece.CutMaterialSlot) != EMeshClipResult::Captured)
				continue;

			Piece.CapturedMeshInPhoto = MeshToWorld * WorldToAnchor;
			const FTransform BoxToWorld(PlatformBox.GetWorldRotation(), PlatformBox.GetWorldLocation(), PlatformBox.GetWorldScale3D());
			Piece.BoxInPhoto = BoxToWorld.GetRelativeTransform(Anchor);
			Piece.MeshInBox = Mesh.GetTransform();
			Piece.BoxExtent = PlatformBox.BoxExtent;
			Piece.bPhotoCaptureTarget = false;
			Piece.Mobility = PlatformBox.GetMobility();
			Piece.BodySettings = std::make_shared<FBodyInstance>();
			Piece.BodySettings->CopyBodyInstancePropertiesFrom(PlatformBox.GetBodyInstance());
			for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
				Piece.Materials.Add(Mesh.GetMaterial(Slot));
			Data->Pieces.Add(std::move(Piece));
		}

	Data->Texture = NewTexture;
	Data->PhotoVolume = ToLocalVolume(Volume, AnchorMatrix);
	Data->PhotoToClip = AnchorMatrix * CroppedViewProjection;
	const FVector LocalForward = WorldToAnchor.TransformVector(SceneView.ViewForward).GetSafeNormal();
	const float BackdropDepth = std::max(FarDepth, SceneView.FarClip * 0.5f);
	Data->BackdropMesh = BuildPhotoBackdropMeshData(Data->PhotoToClip, LocalForward, BackdropDepth);
	Data->Aspect = static_cast<float>(CapturedFrame.Width) / static_cast<float>(CapturedFrame.Height);

	PreCaptured = std::move(Data);
	CapturedSceneTexture = std::move(NewTexture);
	RefreshPhotoVisual();
	KRS_LOG(Info, "[PhotoPuzzle] Studio-captured pickup '{}': {} pieces ({}x{})",
		PhotoTitle, PreCaptured->Pieces.Num(), CapturedFrame.Width, CapturedFrame.Height);
	return true;
}

struct APhotoPuzzlePlayerController::FPendingCapture
{
	struct FTarget
	{
		TWeakObjectPtr<APhotoPuzzlePlatform> Platform;
		TWeakObjectPtr<UStaticMesh> Source;
		FMatrix MeshToWorld;
	};

	TSharedPtr<UTexture2D> Texture;
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<FTarget> Targets;
	TArray<TWeakObjectPtr<AActor>> BlockedActors;
	FFrustumPlanes WorldVolume;
	FFrustumPlanes PhotoVolume;
	FMatrix PhotoToClip;
	FStaticMeshData BackdropMesh;
	uint32 Width = 0;
	uint32 Height = 0;
};

namespace
{
	constexpr float ShutterCloseDuration = 0.16f;
	constexpr float ShutterHoldDuration = 0.08f;
	constexpr float ShutterOpenDuration = 0.24f;
	constexpr float ShutterTotalDuration = ShutterCloseDuration + ShutterHoldDuration + ShutterOpenDuration;
}

UPhotoPuzzleFrame::UPhotoPuzzleFrame()
	: FilmAspect(FPhotoCameraState::FilmAspect)
{
}

void UPhotoPuzzleFrame::TriggerShutter()
{
	ShutterElapsed = 0.0f;
}

void UPhotoPuzzleFrame::UpdateShutter(float DeltaTime)
{
	if (ShutterElapsed < 0.0f)
		return;
	ShutterElapsed += DeltaTime;
	if (ShutterElapsed >= ShutterTotalDuration)
		ShutterElapsed = -1.0f;
}

bool UPhotoPuzzleFrame::IsShutterPlaying() const
{
	return ShutterElapsed >= 0.0f && ShutterElapsed < ShutterTotalDuration;
}

void UPhotoPuzzleFrame::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;

	if (bShowCaptureFrame)
	{
		const auto Frame = FPhotoFrame::Centered(static_cast<uint32>(CachedRect.W), static_cast<uint32>(CachedRect.H),
			FPhotoCameraState::FrameHeightOnScreen, FilmAspect);
		const float Left = CachedRect.X + Frame.X;
		const float Top = CachedRect.Y + Frame.Y;
		const float Right = Left + Frame.Width;
		const float Bottom = Top + Frame.Height;

		if (IsShutterPlaying())
		{
			float Coverage = 0.0f;
			if (ShutterElapsed < ShutterCloseDuration)
			{
				const float T = std::clamp(ShutterElapsed / ShutterCloseDuration, 0.0f, 1.0f);
				Coverage = T * T; // 빠르게 내려오며 닫힘 (Ease-In)
			}
			else if (ShutterElapsed < ShutterCloseDuration + ShutterHoldDuration)
			{
				Coverage = 1.0f;
			}
			else
			{
				const float T = std::clamp((ShutterElapsed - ShutterCloseDuration - ShutterHoldDuration) / ShutterOpenDuration, 0.0f, 1.0f);
				const float Inv = 1.0f - T;
				Coverage = Inv * Inv; // 부드럽게 올라가며 열림 (Ease-Out)
			}

			const float BladeHeight = Frame.Height * 0.5f * Coverage;
			if (BladeHeight > 0.5f)
			{
				const FLinearColor CurtainColor(0.03f, 0.03f, 0.035f, 0.98f * ParentOpacity);
				const float FrameWidth = static_cast<float>(Frame.Width);
				// 위·아래 셔터 블레이드가 중앙으로 동시에 닫혔다가 다시 열림
				DrawList.AddRect({ Left, Top, FrameWidth, BladeHeight }, CurtainColor);
				DrawList.AddRect({ Left, Bottom - BladeHeight, FrameWidth, BladeHeight }, CurtainColor);

				if (Coverage < 0.999f)
				{
					const FLinearColor EdgeColor(0.35f, 0.35f, 0.38f, 0.9f * ParentOpacity);
					const float TopEdgeY = Top + BladeHeight;
					const float BottomEdgeY = Bottom - BladeHeight;
					DrawList.AddLine(FVector2(Left, TopEdgeY), FVector2(Right, TopEdgeY), 2.0f, EdgeColor);
					DrawList.AddLine(FVector2(Left, BottomEdgeY), FVector2(Right, BottomEdgeY), 2.0f, EdgeColor);
				}
			}
		}

		const FLinearColor Color(1.0f, 1.0f, 1.0f, 0.65f * ParentOpacity);
		DrawList.AddLine(FVector2(Left, Top), FVector2(Right, Top), 2.0f, Color);
		DrawList.AddLine(FVector2(Right, Top), FVector2(Right, Bottom), 2.0f, Color);
		DrawList.AddLine(FVector2(Right, Bottom), FVector2(Left, Bottom), 2.0f, Color);
		DrawList.AddLine(FVector2(Left, Bottom), FVector2(Left, Top), 2.0f, Color);
	}

	if (bShowCrosshair)
	{
		const float CX = CachedRect.X + CachedRect.W * 0.5f;
		const float CY = CachedRect.Y + CachedRect.H * 0.5f;
		if (bInteractFocused)
		{
			const FLinearColor FocusColor(1.0f, 0.92f, 0.45f, 0.95f * ParentOpacity);
			const float Half = 7.0f;
			DrawList.AddLine(FVector2(CX - Half, CY - Half), FVector2(CX + Half, CY - Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX + Half, CY - Half), FVector2(CX + Half, CY + Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX + Half, CY + Half), FVector2(CX - Half, CY + Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX - Half, CY + Half), FVector2(CX - Half, CY - Half), 2.0f, FocusColor);
			DrawList.AddRect(FUIRect{CX - 2.0f, CY - 2.0f, 4.0f, 4.0f}, FocusColor);
		}
		else
		{
			const FLinearColor DotColor(1.0f, 1.0f, 1.0f, 0.75f * ParentOpacity);
			DrawList.AddRect(FUIRect{CX - 2.0f, CY - 2.0f, 4.0f, 4.0f}, DotColor);
		}
	}
}

void UPhotoPuzzleImage::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;

	const float ThumbW = std::max(ThumbnailSize.X, 1.0f);
	const float ThumbH = std::max(ThumbnailSize.Y, 1.0f);
	const float PhotoAspect = ThumbW / ThumbH;

	// Ready 위치: 오른쪽 아래 썸네일
	const FUIRect ReadyRect{
		CachedRect.X + CachedRect.W - 28.0f - ThumbW,
		CachedRect.Y + CachedRect.H - 74.0f - ThumbH,
		ThumbW,
		ThumbH
	};

	// Aiming 위치: 화면 중앙 카메라 촬영 영역
	const auto Frame = FPhotoFrame::Centered(static_cast<uint32>(CachedRect.W), static_cast<uint32>(CachedRect.H),
		FPhotoCameraState::FrameHeightOnScreen, PhotoAspect);
	const FUIRect AimRect{
		CachedRect.X + Frame.X,
		CachedRect.Y + Frame.Y,
		static_cast<float>(Frame.Width),
		static_cast<float>(Frame.Height)
	};

	const float ClampedAlpha = std::clamp(AimAlpha, 0.0f, 1.0f);
	const float Ease = ClampedAlpha * (2.0f - ClampedAlpha); // Ease-Out
	const auto LerpF = [](float A, float B, float T) { return A + (B - A) * T; };

	const float ReadyCX = ReadyRect.X + ReadyRect.W * 0.5f;
	const float ReadyCY = ReadyRect.Y + ReadyRect.H * 0.5f;
	const float AimCX = AimRect.X + AimRect.W * 0.5f;
	const float AimCY = AimRect.Y + AimRect.H * 0.5f;

	const float DrawW = LerpF(ReadyRect.W, AimRect.W, Ease);
	const float DrawH = LerpF(ReadyRect.H, AimRect.H, Ease);
	const float DrawCX = LerpF(ReadyCX, AimCX, Ease);
	const float DrawCY = LerpF(ReadyCY, AimCY, Ease);
	const FUIRect DrawRect{ DrawCX - DrawW * 0.5f, DrawCY - DrawH * 0.5f, DrawW, DrawH };

	const float EffectiveAngle = RotationDeg * Ease;
	const float Rad = EffectiveAngle * (3.14159265f / 180.0f);
	const float CosA = std::cos(Rad);
	const float SinA = std::sin(Rad);
	const auto RotatePoint = [&](const FVector2& Pt)
	{
		const float DX = Pt.X - DrawCX;
		const float DY = Pt.Y - DrawCY;
		return FVector2(DrawCX + DX * CosA - DY * SinA, DrawCY + DX * SinA + DY * CosA);
	};

	// 불투명하게 그려 실제 월드 위에 사진이 겹쳐지는 착시 효과를 유지한다
	const float Opacity = ParentOpacity * RenderOpacity;
	FLinearColor Color = ColorAndOpacity;
	Color.A *= Opacity;

	if (UTexture2D* Tex = GetTexture())
		DrawList.AddRotatedImage(DrawRect, EffectiveAngle, Tex, Color);
	else
		DrawList.AddRect(DrawRect, Color);

	// 사진 테두리
	const FLinearColor BorderColor(1.0f, 1.0f, 1.0f, 0.75f * Opacity);
	const FVector2 C0 = RotatePoint(FVector2(DrawRect.X, DrawRect.Y));
	const FVector2 C1 = RotatePoint(FVector2(DrawRect.X + DrawRect.W, DrawRect.Y));
	const FVector2 C2 = RotatePoint(FVector2(DrawRect.X + DrawRect.W, DrawRect.Y + DrawRect.H));
	const FVector2 C3 = RotatePoint(FVector2(DrawRect.X, DrawRect.Y + DrawRect.H));
	DrawList.AddLine(C0, C1, 2.0f, BorderColor);
	DrawList.AddLine(C1, C2, 2.0f, BorderColor);
	DrawList.AddLine(C2, C3, 2.0f, BorderColor);
	DrawList.AddLine(C3, C0, 2.0f, BorderColor);

	if (!bShowMeshOverlay)
		return;

	const auto ToImage = [&](const FVector2& Point)
	{
		return RotatePoint(FVector2(DrawRect.X + Point.X * DrawRect.W, DrawRect.Y + Point.Y * DrawRect.H));
	};
	for (const FOverlayTriangle& Triangle : OverlayTriangles)
	{
		const FLinearColor TriColor = Triangle.bCut ? FLinearColor(1.0f, 0.55f, 0.1f, Opacity) :
			FLinearColor(0.1f, 0.9f, 1.0f, Opacity * 0.8f);
		const float Width = Triangle.bCut ? 2.0f : 1.0f;
		const FVector2 A = ToImage(Triangle.Points[0]);
		const FVector2 B = ToImage(Triangle.Points[1]);
		const FVector2 C = ToImage(Triangle.Points[2]);
		DrawList.AddLine(A, B, Width, TriColor);
		DrawList.AddLine(B, C, Width, TriColor);
		DrawList.AddLine(C, A, Width, TriColor);
	}
}

APhotoPuzzleCharacter::APhotoPuzzleCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	SkeletalMeshComponent->SetCollisionProfileName(FName("NoCollision"));
	SkeletalMeshComponent->SetHiddenInGame(true);

	EyeCamera = CreateDefaultSubobject<UCameraComponent>("EyeCamera");
	EyeCamera->SetupAttachment(CapsuleComponent);
	EyeCamera->SetRelativeLocation(FVector(0.0f, 0.0f, 65.0f));
	EyeCamera->SetExternalInputManaged(true);
	// Pitch belongs to the camera so the movement capsule stays upright.
	EyeCamera->bUsePawnControlRotation = true;
}

void APhotoPuzzleCharacter::BeginPlay()
{
	Super::BeginPlay();
	StartLocation = GetActorLocation();
}

void APhotoPuzzleCharacter::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	auto* PC = Cast<APhotoPuzzlePlayerController>(GetWorld()->GetPlayerController());
	if (PC && PC->IsRewinding())
		return;
	if (GetActorLocation().Z < StartLocation.Z - 1000.0f)
	{
		if (PC && PC->StartAutoRewind())
			return;
		CharacterMovementComponent->StopMovementImmediately();
		CapsuleComponent->SetWorldLocation(StartLocation, false);
	}
}

APhotoPuzzlePlayerController::APhotoPuzzlePlayerController()
{
	SetShowMouseCursor(false);
	SetRootComponent(CreateDefaultSubobject<USceneComponent>("PhotoPlacementRoot"));
}

APhotoPuzzlePlayerController::~APhotoPuzzlePlayerController()
{
	ClearPreviews();
}

void APhotoPuzzlePlayerController::BeginPlay()
{
	Super::BeginPlay();
	PhotoPolicy = std::make_unique<FLuaScriptInstance>();
	PhotoPolicy->Load(this, "Content/Scripts/PhotoPuzzlePolicy.lua");
	ValidPreviewMaterial = MakePhotoMaterial(FVector4(0.04f, 0.9f, 0.7f, 0.57f), EMaterialBlendMode::Translucent);
	BlockedPreviewMaterial = MakePhotoMaterial(FVector4(1.0f, 0.12f, 0.08f, 0.57f), EMaterialBlendMode::Translucent);
	CreateHeldPhotoCard();

	bool bHasWorldPhotoPickup = false;
	if (UWorld* World = GetWorld())
	{
		for (ULevel* Level : World->GetLevels())
			for (AActor* Actor : Level->GetActors())
				if (Cast<APhotoPickupActor>(Actor))
				{
					bHasWorldPhotoPickup = true;
					break;
				}
	}
	if (!bHasWorldPhotoPickup)
		GrantStarterBridgePhoto(GetBridgePhoto().ImagePath);

	PhotoHUD = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(PhotoHUD);
	PhotoFrame = NewObject<UPhotoPuzzleFrame>(Canvas);
	PhotoFrame->Anchors = FVector4(0, 0, 1, 1);
	PhotoFrame->Offsets = FVector4(0, 0, 0, 0);
	PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Canvas->AddChild(PhotoFrame);

	PhotoImage = NewObject<UPhotoPuzzleImage>(Canvas);
	PhotoImage->TexturePath = GetBridgePhoto().ImagePath;
	PhotoImage->OnLoaded();
	PhotoImage->Anchors = FVector4(0, 0, 1, 1);
	PhotoImage->Offsets = FVector4(0, 0, 0, 0);
	PhotoImage->SetThumbnailSize(FVector2(300.0f, 188.0f));
	PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
	Canvas->AddChild(PhotoImage);

	PhotoPrompt = NewObject<UTextBlock>(Canvas);
	PhotoPrompt->Anchors = FVector4(0.5f, 1, 0.5f, 1);
	PhotoPrompt->Offsets = FVector4(0, -28, 0, 0);
	PhotoPrompt->AlignmentX = 0.5f;
	PhotoPrompt->AlignmentY = 1;
	PhotoPrompt->FontSize = 24;
	Canvas->AddChild(PhotoPrompt);

	PhotoHUD->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	PhotoHUD->SetRootWidget(Canvas);
	PhotoHUD->SetOwningWorld(GetWorld());
	PhotoHUD->OnDestroyed = [this]() {
		PhotoHUD = nullptr;
		PhotoFrame = nullptr;
		PhotoImage = nullptr;
		PhotoPrompt = nullptr;
	};
	PhotoHUD->AddToViewport();
	if (!PhotoHUD->IsInViewport())
		PhotoHUD->Destroy();
}

void APhotoPuzzlePlayerController::EndPlay()
{
	ClearInteractionFocus();
	if (bRewinding)
		StopRewind();
	if (PhotoModifier.IsValid())
		PhotoModifier->CancelCapture();
	if (HeldPhotoPictureMaterial)
		HeldPhotoPictureMaterial->SetBaseColorTexture(nullptr);
	PendingCapture.reset();
	bCapturePending = false;
	bBackdropCapturePending = false;
	++CaptureGeneration;
	ClearPreviews();
	PhotoPolicy.reset();
	if (PhotoHUD)
		PhotoHUD->Destroy();
	HeldActor.Reset();
	AligningPerspective.Reset();
	PerspectiveInputCooldown = 0.0f;
	bPerspectiveLookInputThisFrame = false;
	HeldState = EHeldObjectState::None;
	HoldState = EPhotoHoldState::None;
	AimBlendAlpha = 0.0f;
	PhotoRollAngle = 0.0f;
	bPlaceHolding = false;
	PlaceHoldTime = 0.0f;
	RewindSamples.Reset();
	RewindEvents.Reset();
	CapturedTexture.reset();
	BackdropTexture.reset();
	Super::EndPlay();
}

void APhotoPuzzlePlayerController::CreateHeldPhotoCard()
{
	HeldPhotoRoot = Cast<USceneComponent>(AddComponent(USceneComponent::StaticClass(), NAME_None));
	HeldPhotoFrameMesh = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
	HeldPhotoFrameMesh->SetupAttachment(HeldPhotoRoot);
	HeldPhotoFrameMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	HeldPhotoFrameMesh->SetCollisionProfileName(FName("NoCollision"));
	HeldPhotoFrameMesh->bCastShadow = false;
	HeldPhotoFrameMesh->SetVisibility(false);
	if (UMaterial* PaperMat = MakePhotoMaterial(FVector4(0.95f, 0.94f, 0.90f, 1.0f), EMaterialBlendMode::Opaque))
		HeldPhotoFrameMesh->SetMaterial(0, PaperMat);

	HeldPhotoPictureMesh = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
	HeldPhotoPictureMesh->SetupAttachment(HeldPhotoRoot);
	HeldPhotoPictureMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Plane"));
	HeldPhotoPictureMesh->SetCollisionProfileName(FName("NoCollision"));
	HeldPhotoPictureMesh->bCastShadow = false;
	HeldPhotoPictureMesh->SetVisibility(false);

	if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
	{
		HeldPhotoPictureMaterial = UMaterial::CreateInstance(Base);
		HeldPhotoPictureMaterial->BaseColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
		HeldPhotoPictureMaterial->BlendMode = EMaterialBlendMode::Opaque;
		HeldPhotoPictureMaterial->ShadingModel = EMaterialShadingModel::Unlit;
		HeldPhotoPictureMaterial->bTwoSided = true;
		HeldPhotoPictureMaterial->SyncLegacyStates();
		HeldPhotoPictureMesh->SetMaterial(0, HeldPhotoPictureMaterial);
	}

	UpdateHeldPhotoVisual(nullptr, HeldPhotoAspect);
}

void APhotoPuzzlePlayerController::UpdateHeldPhotoVisual(UTexture2D* Texture, float Aspect)
{
	HeldPhotoAspect = std::clamp(Aspect, 0.6f, 2.2f);
	constexpr float PhotoWidth = 15.0f;
	const float PhotoHeight = PhotoWidth / HeldPhotoAspect;
	constexpr float SideBorder = 1.4f;
	constexpr float TopBorder = 1.4f;
	constexpr float BottomBorder = 3.6f;

	if (HeldPhotoFrameMesh)
	{
		const float FrameWidth = PhotoWidth + SideBorder * 2.0f;
		const float FrameHeight = PhotoHeight + TopBorder + BottomBorder;
		HeldPhotoFrameMesh->SetRelativeLocation(FVector(0.0f, 0.0f, (TopBorder - BottomBorder) * 0.5f));
		HeldPhotoFrameMesh->SetRelativeScale3D(FVector(0.008f, FrameWidth / 100.0f, FrameHeight / 100.0f));
	}
	if (HeldPhotoPictureMesh)
	{
		HeldPhotoPictureMesh->SetTransform(FTransform(
			MakePlaneFacingCameraQuat(),
			FVector(-0.55f, 0.0f, 0.0f),
			FVector(PhotoWidth / 100.0f, PhotoHeight / 100.0f, 1.0f)));
	}
	if (HeldPhotoPictureMaterial)
	{
		HeldPhotoPictureMaterial->SetBaseColorTexture(Texture);
		HeldPhotoPictureMaterial->bInverseToneMap = (CapturedTexture != nullptr && Texture == CapturedTexture.get());
		HeldPhotoPictureMaterial->SyncLegacyStates();
	}
}

void APhotoPuzzlePlayerController::UpdateHeldPhotoTransform(APhotoPuzzleCharacter& Character)
{
	if (!HeldPhotoRoot)
		return;

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Right = CamQuat.GetRightVector();
	const FVector Up = CamQuat.GetUpVector();

	// 그냥 들고 있을 때(Ready)는 우하단 손 위치에 폴라로이드 카드를 표시한다
	const FVector Location = View.Location + Forward * 36.0f + Right * 11.5f + Up * -9.5f;
	const FQuat HandTilt = FRotator(6.0f, -12.0f, -4.0f).Quaternion();
	HeldPhotoRoot->SetTransform(FTransform(CamQuat * HandTilt, Location, FVector(1.0f, 1.0f, 1.0f)));
}

void APhotoPuzzlePlayerController::GrantStarterBridgePhoto(const FString& ImagePath)
{
	GrantPresetPhoto("Bridge", ImagePath);
}

void APhotoPuzzlePlayerController::GrantPresetPhoto(const FString& PresetName, const FString& ImagePath)
{
	PhotoPieces.Reset();
	const UStaticMesh* CubeMesh = UAssetManager::GetAssetByPath<UStaticMesh>(GetBridgePhoto().MeshPath);
	const auto AddBoxPiece = [&](const FTransform& BoxInPhoto, const FVector4& Color)
	{
		FPhotoPuzzlePiece& Piece = PhotoPieces.Emplace_GetRef();
		if (CubeMesh)
			Piece.CapturedMesh = CubeMesh->GetMeshData();
		Piece.Materials.Add(MakePhotoMaterial(Color, EMaterialBlendMode::Opaque));
		Piece.BoxInPhoto = BoxInPhoto;
		Piece.CapturedMeshInPhoto = BoxInPhoto.GetLocalMatrix();
	};

	if (PresetName == "AharonStairRoom")
	{
		// 아하론 테라스 흑백 사진 #1: 진입 바닥 + 4단 계단(+120cm) + 상단 실내 바닥 + 좌우 벽 + 천장 들보
		const FVector4 BwLight(0.84f, 0.84f, 0.84f, 1.0f);
		const FVector4 BwMid(0.56f, 0.56f, 0.56f, 1.0f);
		const FVector4 BwDark(0.24f, 0.24f, 0.24f, 1.0f);
		const FVector4 BwStep(0.74f, 0.74f, 0.74f, 1.0f);

		// 진입 평지 바닥 (X: -430 ~ -210, 상단 Z = 0)
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(-320, 0, -15), FVector(2.2f, 3.0f, 0.30f)), BwLight);
		// 4단 계단 (각 단 높이 30cm -> 총 +120cm, X: -210 ~ +50)
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(-177.5f, 0, 15), FVector(0.65f, 3.0f, 0.30f)), BwStep);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(-112.5f, 0, 30), FVector(0.65f, 3.0f, 0.60f)), BwStep);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(-47.5f, 0, 45), FVector(0.65f, 3.0f, 0.90f)), BwStep);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(17.5f, 0, 60), FVector(0.65f, 3.0f, 1.20f)), BwStep);
		// 상단 실내 바닥 (X: +50 ~ +430, 상단 Z = 120)
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(240, 0, 105), FVector(3.8f, 3.0f, 0.30f)), BwMid);
		// 왼쪽 화단 난간 벽 & 오른쪽 벽 + 선반
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(0, -165, 110), FVector(8.6f, 0.30f, 2.2f)), BwDark);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(0, 165, 165), FVector(8.6f, 0.30f, 3.3f)), BwLight);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(-60, 135, 165), FVector(1.8f, 0.30f, 0.90f)), BwDark);
		// 오픈 슬릿 천장 들보 2개
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(-120, 0, 325), FVector(1.6f, 3.6f, 0.25f)), BwLight);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(160, 0, 325), FVector(1.8f, 3.6f, 0.25f)), BwLight);

		VolumeInPhoto = MakeBoxVolume(FTransform(FRotator(0, 0, 0), FVector(0, 0, 155), FVector(8.6f, 3.6f, 3.7f)),
			FVector(50.0f, 50.0f, 50.0f));
	}
	else if (PresetName == "AharonArchPassage")
	{
		// 아하론 테라스 흑백 사진 #2: 어두운 진입 바닥 + 아치 문 벽 + 밝은 통로 바닥 + 좌측 수납장
		const FVector4 BwLight(0.86f, 0.86f, 0.86f, 1.0f);
		const FVector4 BwMid(0.58f, 0.58f, 0.58f, 1.0f);
		const FVector4 BwDark(0.22f, 0.22f, 0.22f, 1.0f);

		// 진입 어두운 바닥 (X: -420 ~ 0, 상단 Z = 0) & 통과 후 밝은 바닥 (X: 0 ~ +420)
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(-210, 0, -15), FVector(4.2f, 3.4f, 0.30f)), BwDark);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(210, 0, -15), FVector(4.2f, 3.4f, 0.30f)), BwLight);
		// 아치 문 좌·우 벽 (중앙 개구부 Y: -75 ~ +75, 높이 220cm)
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(20, -125, 145), FVector(0.55f, 1.0f, 2.9f)), BwMid);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(20, 125, 145), FVector(0.55f, 1.0f, 2.9f)), BwMid);
		// 아치 상인방 + 좌·우 모서리 45도 보강 블록
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(20, 0, 255), FVector(0.55f, 1.5f, 0.70f)), BwLight);
		AddBoxPiece(FTransform(FRotator(0, 0, 45), FVector(20, -62, 212), FVector(0.50f, 0.32f, 0.32f)), BwMid);
		AddBoxPiece(FTransform(FRotator(0, 0, -45), FVector(20, 62, 212), FVector(0.50f, 0.32f, 0.32f)), BwMid);
		// 좌측 낮은 수납장 & 우측 테라스 난간
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(-45, -125, 40), FVector(0.55f, 0.85f, 0.80f)), BwDark);
		AddBoxPiece(FTransform(FRotator(0, 0, 0), FVector(230, 155, 55), FVector(3.8f, 0.25f, 1.1f)), BwMid);

		VolumeInPhoto = MakeBoxVolume(FTransform(FRotator(0, 0, 0), FVector(0, 0, 140), FVector(8.4f, 3.6f, 3.4f)),
			FVector(50.0f, 50.0f, 50.0f));
	}
	else
	{
		// 기본 다리 사진 ("Bridge")
		AddBoxPiece(GetBridgePhoto().PlatformInPhoto, FVector4(0.12f, 0.55f, 0.5f, 1.0f));
		VolumeInPhoto = MakeBoxVolume(PhotoPieces[0].BoxInPhoto, PhotoPieces[0].BoxExtent);
	}

	PhotoToClip = FMatrix();
	PhotoBackdropMesh = FStaticMeshData{};
	CapturedTexture.reset();
	BackdropTexture.reset();
	StarterPhotoImagePath = ImagePath.empty() ? GetBridgePhoto().ImagePath : ImagePath;
	bHasPhoto = true;
	bPhotoUsed = false;
	bPhotoPreviewDirty = true;
	RebuildPreviews();

	UTexture2D* StarterTex = UAssetManager::Get().LoadTexture(StarterPhotoImagePath, false);
	UpdateHeldPhotoVisual(StarterTex, 300.0f / 188.0f);
	if (PhotoImage)
	{
		PhotoImage->TexturePath = StarterPhotoImagePath;
		PhotoImage->OnLoaded();
		PhotoImage->SetThumbnailSize(FVector2(300.0f, 188.0f));
		PhotoImage->SetMeshOverlay({}, FMatrix());
	}
}

void APhotoPuzzlePlayerController::SetPhotoHeld(bool bInHeld)
{
	if (bInHeld && (!bHasPhoto || bPhotoUsed || HeldState == EHeldObjectState::Item))
		return;

	PlacementStatus.clear();
	bPlaceHolding = false;
	PlaceHoldTime = 0.0f;
	PhotoRollAngle = 0.0f;
	AimBlendAlpha = 0.0f;
	if (bInHeld)
	{
		HoldState = EPhotoHoldState::Ready;
		HeldState = EHeldObjectState::Photo;
		if (bPhotoPreviewDirty)
		{
			RebuildPreviews();
			bPhotoPreviewDirty = false;
		}
	}
	else
	{
		HoldState = EPhotoHoldState::None;
		if (HeldState == EHeldObjectState::Photo)
			HeldState = HeldActor.IsValid() ? EHeldObjectState::Item : EHeldObjectState::None;
	}
}

void APhotoPuzzlePlayerController::ClearInteractionFocus()
{
	if (FocusedInteractable.IsValid())
		FocusedInteractable->SetHighlighted(false);
	FocusedInteractable.Reset();
}

void APhotoPuzzlePlayerController::UpdateInteractionFocus(APhotoPuzzleCharacter& Character)
{
	// 배터리 등 월드 아이템을 이미 들고 있을 때는 다른 상호작용 타겟 하이라이트를 끈다
	if (HeldState == EHeldObjectState::Item)
	{
		ClearInteractionFocus();
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		ClearInteractionFocus();
		return;
	}

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FVector Start = View.Location;
	const FVector End = Start + View.Rotation.Quaternion().GetForwardVector() * InteractTraceDistance;

	FCollisionQueryParams Params(&Character);
	if (HeldActor.IsValid())
		Params.AddIgnoredActor(HeldActor.Get());

	FHitResult Hit;
	UInteractableComponent* NextFocus = nullptr;
	if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params))
	{
		if (AActor* HitActor = Hit.GetActor())
		{
			if (UInteractableComponent* Interactable = PhotoInteraction::Find(HitActor);
				Interactable && Interactable->bInteractable && !Interactable->IsHeld() &&
				Hit.Distance <= Interactable->MaxInteractDistance)
			{
				NextFocus = Interactable;
			}
		}
	}

	if (FocusedInteractable.Get() != NextFocus)
	{
		if (FocusedInteractable.IsValid())
			FocusedInteractable->SetHighlighted(false);
		FocusedInteractable = NextFocus;
		if (FocusedInteractable.IsValid())
			FocusedInteractable->SetHighlighted(true);
	}
}

void APhotoPuzzlePlayerController::TryPickUp(APhotoPuzzleCharacter& Character, AActor& Target, UInteractableComponent& Interactable)
{
	if (Interactable.Kind == EInteractableKind::Holdable)
	{
		if (IsPhotoHeld())
			SetPhotoHeld(false);
		ClearInteractionFocus();

		Interactable.BeginHold();
		HeldActor = &Target;
		HeldState = EHeldObjectState::Item;
		bSnapHeldItem = false;
		KRS_LOG(Info, "[PhotoPuzzle] Picked up item: {}", Interactable.DisplayName);
		return;
	}

	if (Interactable.Kind == EInteractableKind::Generic)
	{
		if (auto* Exit = Cast<APhotoPuzzleExit>(&Target))
		{
			ClearInteractionFocus();
			Exit->TriggerExit();
		}
		return;
	}

	if (Interactable.Kind == EInteractableKind::PhotoPickup)
	{
		auto* Pickup = Cast<APhotoPickupActor>(&Target);
		if (!Pickup || Pickup->IsPickedUp())
			return;
		ClearInteractionFocus();

		PushPhotoEvent({}, {}, Pickup);
		Pickup->SetPickedUp(true);
		if (Pickup->bCaptureFromScene)
		{
			if (!Pickup->HasCapturedPhotoData())
				Pickup->CaptureFromWorld();
			if (const FPreCapturedPhoto* Data = Pickup->GetPreCapturedPhoto())
			{
				PhotoPieces = Data->Pieces;
				VolumeInPhoto = Data->PhotoVolume;
				PhotoToClip = Data->PhotoToClip;
				PhotoBackdropMesh = Data->BackdropMesh;
				CapturedTexture = Data->Texture;
				BackdropTexture = Data->Texture;
				StarterPhotoImagePath.clear();
				bHasPhoto = true;
				bPhotoUsed = false;
				bPhotoPreviewDirty = true;
				RebuildPreviews();
				UpdateHeldPhotoVisual(CapturedTexture.get(), Data->Aspect);
				if (PhotoImage)
				{
					PhotoImage->SetTexture(CapturedTexture.get());
					const float ThumbW = 300.0f * std::min(1.0f, Data->Aspect);
					const float ThumbH = ThumbW / Data->Aspect;
					PhotoImage->SetThumbnailSize(FVector2(ThumbW, ThumbH));
					PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
				}
			}
			else if (Pickup->bUseStarterBridgePhoto)
			{
				GrantPresetPhoto(Pickup->PhotoPreset, Pickup->ImagePath);
			}
		}
		else if (Pickup->bUseStarterBridgePhoto)
			GrantPresetPhoto(Pickup->PhotoPreset, Pickup->ImagePath);
		else
		{
			StarterPhotoImagePath = Pickup->ImagePath;
			bHasPhoto = true;
			bPhotoUsed = false;
			UpdateHeldPhotoVisual(Pickup->GetPhotoTexture(), 300.0f / 188.0f);
		}
		CaptureStatus = "Picked up " + Pickup->PhotoTitle;
		SetPhotoHeld(true);
		KRS_LOG(Info, "[PhotoPuzzle] Picked up photo: {} ({} pieces)", Pickup->PhotoTitle, PhotoPieces.Num());
	}
}

void APhotoPuzzlePlayerController::UpdateHeldItem(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	AActor* Item = HeldActor.Get();
	if (!Item || !GetWorld() || GetWorld()->IsPendingDestroy(Item))
	{
		HeldActor.Reset();
		if (HeldState == EHeldObjectState::Item)
			HeldState = EHeldObjectState::None;
		return;
	}

	UInteractableComponent* Interactable = PhotoInteraction::Find(Item);
	USceneComponent* Root = Item->GetRootComponent();
	if (!Interactable || !Root)
		return;

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Right = CamQuat.GetRightVector();
	const FVector Up = CamQuat.GetUpVector();

	const FVector DesiredPos = View.Location + Forward * Interactable->HoldOffset.X +
		Right * Interactable->HoldOffset.Y + Up * Interactable->HoldOffset.Z;
	const FRotator TargetRot(
		Interactable->HoldRotation.Pitch,
		View.Rotation.Yaw + Interactable->HoldRotation.Yaw,
		Interactable->HoldRotation.Roll);
	const FQuat TargetQuat = TargetRot.Quaternion();

	// 벽에 가까이 붙었을 때 들고 있는 배터리가 벽을 뚫지 않도록 스윕으로 앞쪽으로 당긴다
	FVector SafePos = DesiredPos;
	const FVector HalfExtent = GetActorHalfExtent(*Item);
	FCollisionQueryParams Params(&Character);
	Params.AddIgnoredActor(Item);
	FHitResult SweepHit;
	if (GetWorld()->SweepSingleByChannel(SweepHit, View.Location, DesiredPos, TargetQuat, ECC_WorldStatic,
		FCollisionShape::MakeBox(HalfExtent * 0.9f), Params) && SweepHit.bBlockingHit)
	{
		const float PullBack = std::max(0.0f, SweepHit.Time - 0.05f);
		SafePos = View.Location + (DesiredPos - View.Location) * PullBack;
	}

	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	const float Alpha = bSnapHeldItem ? 1.0f : (1.0f - std::exp(-HeldItemLerpSpeed * Dt));
	bSnapHeldItem = false;

	const FVector CurrentPos = Root->GetWorldLocation();
	const FVector NextPos = CurrentPos + (SafePos - CurrentPos) * Alpha;
	Root->SetWorldLocationAndRotation(NextPos, TargetRot, false);
}

void APhotoPuzzlePlayerController::DropHeldItem(APhotoPuzzleCharacter& Character)
{
	AActor* Item = HeldActor.Get();
	if (!Item)
	{
		HeldState = EHeldObjectState::None;
		return;
	}

	UInteractableComponent* Interactable = PhotoInteraction::Find(Item);
	if (!Interactable)
	{
		HeldActor.Reset();
		HeldState = EHeldObjectState::None;
		return;
	}

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Up = CamQuat.GetUpVector();
	const FRotator DropRot(0.0f, View.Rotation.Yaw + Interactable->HoldRotation.Yaw, 0.0f);
	const FQuat DropQuat = DropRot.Quaternion();

	const FVector IdealDrop = View.Location + Forward * HeldItemDropDistance + Up * -12.0f;
	const FVector HalfExtent = GetActorHalfExtent(*Item);
	FCollisionQueryParams Params(&Character);
	Params.AddIgnoredActor(Item);

	FVector DropPos = IdealDrop;
	FHitResult SweepHit;
	if (GetWorld()->SweepSingleByChannel(SweepHit, View.Location, IdealDrop, DropQuat, ECC_WorldStatic,
		FCollisionShape::MakeBox(HalfExtent + FVector(2.0f, 2.0f, 2.0f)), Params) && SweepHit.bBlockingHit)
	{
		DropPos = SweepHit.bStartPenetrating
			? (View.Location + Forward * 45.0f)
			: (SweepHit.Location + SweepHit.ImpactNormal * 3.0f);
	}

	Interactable->EndHold(FTransform(DropQuat, DropPos, Item->GetActorScale3D()));
	KRS_LOG(Info, "[PhotoPuzzle] Dropped item: {}", Interactable->DisplayName);
	HeldActor.Reset();
	AligningPerspective.Reset();
	PerspectiveInputCooldown = 0.0f;
	bPerspectiveLookInputThisFrame = false;
	HeldState = EHeldObjectState::None;
}

void APhotoPuzzlePlayerController::OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame)
{
	bCapturePending = false;
	TSharedPtr<UTexture2D> NewTexture(Texture);
	if (!NewTexture)
	{
		CaptureStatus = "Capture failed";
		return;
	}

	const float FarDepth = std::min(CaptureMaxDepth, View.FarClip);
	if (Frame.Width == 0 || Frame.Height == 0 || View.ViewRect.Width <= 0.0f || View.ViewRect.Height <= 0.0f ||
		!std::isfinite(FarDepth) || FarDepth <= View.NearClip)
	{
		CaptureStatus = "Invalid photo volume";
		return;
	}

	UWorld& World = *GetWorld();
	auto Capture = std::make_unique<FPendingCapture>();
	const FTransform Anchor = GetPhotoAnchor(View.ViewLocation, View.ViewRotation, true, PlacementAngleSnap);
	const FMatrix AnchorMatrix = Anchor.GetLocalMatrix();
	const FMatrix WorldToAnchor = AnchorMatrix.Inverse();
	const FMatrix CroppedViewProjection = GetCroppedViewProjection(View, Frame);
	FFrustumPlanes Volume = ExtractFrustumPlanes(CroppedViewProjection);
	const float EyeDepth = FVector::Dot(View.ViewForward, View.ViewLocation);
	Volume.Planes[4] = {View.ViewForward, -EyeDepth - View.NearClip};
	Volume.Planes[5] = {-View.ViewForward, EyeDepth + FarDepth};

	for (ULevel* Level : World.GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World.IsPendingDestroy(Actor))
				continue;

			// 촬영 면역 오브젝트가 촬영 볼륨 안에 있으면 셔터 완료 시 보호막 이펙트를 재생한다 (배경판 제외)
			if (!PhotoProtection::CanCapture(Actor) && !Cast<APhotoPuzzleBackdrop>(Actor))
			{
				if (VolumeMayIntersectActorMeshes(Volume, *Actor))
					Capture->BlockedActors.Add(Actor);
				continue;
			}

			auto* Platform = Cast<APhotoPuzzlePlatform>(Actor);
			if (!Platform ||
				!PhotoPolicy->QueryBool("CanCapture", Platform->GetName(), Platform->bPhotoCaptureTarget))
				continue;

			const UStaticMeshComponent& Mesh = Platform->GetMesh();
			const UBoxComponent& Box = Platform->GetBox();
			UStaticMesh* Source = Mesh.GetStaticMesh();
			if (!Source || !Mesh.IsShown(true))
				continue;

			const FMatrix MeshToWorld = Mesh.GetWorldMatrix();
			const float Determinant = MeshToWorld.Determinant();
			if (Determinant == 0.0f || !std::isfinite(Determinant))
				continue;
			uint32 PlaneMask = FrustumAllPlanesMask;
			if (ClassifyBoxInFrustum(Mesh.CalcLocalBounds().GetWorldAABB(MeshToWorld), Volume, PlaneMask) == EFrustumTest::Outside)
				continue;

			if (Platform->HasPhotoCut())
			{
				if (Platform->IntersectsPhotoVolume(Volume))
				{
					CaptureStatus = "Capture blocked - target already cut";
					return;
				}
				continue;
			}

			const FFrustumPlanes Local = ToLocalVolume(Volume, MeshToWorld);

			FPhotoPuzzlePiece Piece;
			const EMeshClipResult Result = ClipClosedConvexMesh(Source->GetMeshData(), Local.Planes, CaptureClipTolerance,
				Piece.CapturedMesh, Piece.CutMaterialSlot);
			if (Result != EMeshClipResult::Captured)
			{
				if (Result == EMeshClipResult::UnsupportedMesh)
				{
					CaptureStatus = "Capture failed - unsupported geometry";
					return;
				}
				continue;
			}

			Piece.CapturedMeshInPhoto = MeshToWorld * WorldToAnchor;
			const FTransform BoxToWorld(Box.GetWorldRotation(), Box.GetWorldLocation(), Box.GetWorldScale3D());
			Piece.BoxInPhoto = BoxToWorld.GetRelativeTransform(Anchor);
			Piece.MeshInBox = Mesh.GetTransform();
			Piece.BoxExtent = Box.BoxExtent;
			Piece.bPhotoCaptureTarget = Platform->bPhotoCaptureTarget;
			Piece.Mobility = Box.GetMobility();
			Piece.BodySettings = std::make_shared<FBodyInstance>();
			Piece.BodySettings->CopyBodyInstancePropertiesFrom(Box.GetBodyInstance());
			for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
				Piece.Materials.Add(Mesh.GetMaterial(Slot));
			Capture->Pieces.Add(std::move(Piece));
			Capture->Targets.Add({TWeakObjectPtr<APhotoPuzzlePlatform>(Platform), TWeakObjectPtr<UStaticMesh>(Source),
				MeshToWorld});
		}

	// The render callback snapshots the intact scene. Apply changes on the next world tick.
	Capture->Texture = std::move(NewTexture);
	Capture->WorldVolume = Volume;
	Capture->PhotoVolume = ToLocalVolume(Volume, AnchorMatrix);
	Capture->PhotoToClip = AnchorMatrix * CroppedViewProjection;
	const FVector LocalForward = WorldToAnchor.TransformVector(View.ViewForward).GetSafeNormal();
	// 배경판은 절삭 볼륨(CaptureMaxDepth)과 분리해 카메라 FarClip의 절반 위치(0.5배)에 배치해 이동 시 Far 클리핑을 방지한다
	const float BackdropDepth = std::max(FarDepth, View.FarClip * 0.5f);
	Capture->BackdropMesh = BuildPhotoBackdropMeshData(Capture->PhotoToClip, LocalForward, BackdropDepth);
	Capture->Width = Frame.Width;
	Capture->Height = Frame.Height;
	PendingCapture = std::move(Capture);
	bCapturePending = true;
}

void APhotoPuzzlePlayerController::FinishPhotoCapture()
{
	auto Capture = std::move(PendingCapture);
	bCapturePending = false;
	UWorld& World = *GetWorld();
	FPhotoWorldChanges Changes;
	for (const FPendingCapture::FTarget& Target : Capture->Targets)
	{
		APhotoPuzzlePlatform* Platform = Target.Platform.Get();
		if (!Platform || !Target.Source.IsValid() || World.IsPendingDestroy(Platform) || Platform->HasPhotoCut() ||
			!PhotoProtection::CanCapture(Platform) || Platform->GetMesh().GetStaticMesh() != Target.Source.Get() ||
			!(Platform->GetMesh().GetWorldMatrix() == Target.MeshToWorld) ||
			!Changes.PrepareCut(*Platform, Capture->WorldVolume))
		{
			CaptureStatus = "Capture failed - original kept";
			return;
		}
	}
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	if (!Changes.Apply(World, CutTargets, Spawned))
	{
		CaptureStatus = "Capture failed - original kept";
		return;
	}

	PushPhotoEvent(std::move(Spawned), std::move(CutTargets));

	const float CapturedAspect = Capture->Height > 0
		? static_cast<float>(Capture->Width) / static_cast<float>(Capture->Height)
		: (300.0f / 188.0f);
	if (PhotoImage)
	{
		PhotoImage->SetTexture(Capture->Texture.get());
		const float ThumbW = 300.0f * std::min(1.0f, CapturedAspect);
		const float ThumbH = ThumbW / CapturedAspect;
		PhotoImage->SetThumbnailSize(FVector2(ThumbW, ThumbH));
	}
	CapturedTexture = std::move(Capture->Texture);
	BackdropTexture = CapturedTexture;
	StarterPhotoImagePath.clear();
	++CaptureGeneration;
	VolumeInPhoto = Capture->PhotoVolume;
	PhotoToClip = Capture->PhotoToClip;
	PhotoBackdropMesh = std::move(Capture->BackdropMesh);
	PhotoPieces = std::move(Capture->Pieces);
	if (PhotoImage)
		PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
	bHasPhoto = true;
	bPhotoUsed = false;
	bPhotoPreviewDirty = true;
	UpdateHeldPhotoVisual(CapturedTexture.get(), CapturedAspect);
	CaptureStatus = PhotoPieces.IsEmpty() ? "Photo captured (no geometry)" : "Photo captured";

	// 셔터 연출: 촬영 영역에 셔터 커튼을 내렸다가 올린다.
	// 사진은 이미 복사됐으므로 셔터가 찍히지 않는다
	if (PhotoFrame)
		PhotoFrame->TriggerShutter();

	// 촬영 볼륨 안에서 보호된 오브젝트에 보호막 반짝임 이펙트 재생
	for (const TWeakObjectPtr<AActor>& BlockedPtr : Capture->BlockedActors)
		if (AActor* Blocked = BlockedPtr.Get(); Blocked && !World.IsPendingDestroy(Blocked))
			PhotoProtection::TriggerBlockedEffect(Blocked);

	// 촬영 볼륨 안의 메시들이 방금 잘려 제거된 직후, 배경판 전용 텍스처를 1프레임 뒤 한 번 더 캡처한다.
	// UI(셔터)는 3D 캡처 이후에 그려지므로 촬영된 오브젝트가 빠진 순수 배경만 깨끗하게 찍힌다.
	if (Changes.Num() > 0 && PhotoModifier.IsValid())
	{
		bBackdropCapturePending = true;
		const uint32 Gen = CaptureGeneration;
		const float Aspect = PhotoFrame ? PhotoFrame->FilmAspect : FPhotoCameraState::FilmAspect;
		PhotoModifier->RequestPuzzleCapture(Aspect, [this, Gen](UTexture2D* Texture, const FSceneView&, const FPhotoFrame&) {
			bBackdropCapturePending = false;
			TSharedPtr<UTexture2D> CleanBackdrop(Texture);
			if (CleanBackdrop && Gen == CaptureGeneration)
				BackdropTexture = std::move(CleanBackdrop);
		});
	}
	KRS_LOG(Info, "[PhotoPuzzle] Captured {} pieces and cut {} sources", PhotoPieces.Num(), Changes.Num());
}

void UPhotoPuzzleImage::SetMeshOverlay(const TArray<FPhotoPuzzlePiece>& Pieces, const FMatrix& PhotoToClip)
{
	OverlayTriangles.Reset();
	for (const FPhotoPuzzlePiece& Piece : Pieces)
	{
		const FStaticMeshData& Mesh = Piece.CapturedMesh;
		const FMatrix LocalToClip = Piece.CapturedMeshInPhoto * PhotoToClip;
		TArray<FVector2> Positions;
		Positions.Reserve(Mesh.Vertices.Num());
		for (const FVertex& Vertex : Mesh.Vertices)
		{
			const FVector4 Clip = LocalToClip.TransformFVector4(FVector4(Vertex.Position, 1.0f));
			const float U = std::clamp(0.5f + 0.5f * Clip.X / Clip.W, 0.0f, 1.0f);
			const float V = std::clamp(0.5f - 0.5f * Clip.Y / Clip.W, 0.0f, 1.0f);
			Positions.Add(FVector2(U, V));
		}
		for (const FStaticMeshSection& Section : Mesh.Sections)
		{
			const bool bCut = static_cast<int32>(Section.MaterialSlotIndex) == Piece.CutMaterialSlot;
			for (uint32 Index = Section.StartIndex; Index < Section.StartIndex + Section.IndexCount; Index += 3)
				OverlayTriangles.Add({{Positions[Mesh.Indices[Index]], Positions[Mesh.Indices[Index + 1]],
					Positions[Mesh.Indices[Index + 2]]}, bCut});
		}
	}
}

void APhotoPuzzlePlayerController::ClearPreviews()
{
	for (UStaticMeshComponent* Preview : PlacementPreviews)
	{
		auto* Anchor = Preview->GetAttachParent();
		DestroyComponent(Preview);
		DestroyComponent(Anchor);
	}
	PlacementPreviews.Reset();
	PreviewMeshes.Reset();
}

void APhotoPuzzlePlayerController::RebuildPreviews()
{
	ClearPreviews();
	for (const FPhotoPuzzlePiece& Piece : PhotoPieces)
	{
		auto* Anchor = Cast<USceneComponent>(AddComponent(USceneComponent::StaticClass(), NAME_None));
		auto* Preview = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
		Preview->SetupAttachment(Anchor);
		Preview->SetVisibility(false);
		Preview->SetCollisionProfileName(FName("NoCollision"));
		Preview->bCastShadow = false;
		Preview->SetTransform(Piece.MeshInBox);
		auto& PreviewMesh = PreviewMeshes.Emplace_GetRef(
			MakePhotoMesh(this, Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot));
		Preview->SetStaticMesh(PreviewMesh.get());
		PlacementPreviews.Add(Preview);
	}
}

void APhotoPuzzlePlayerController::UpdatePlacement(APhotoPuzzleCharacter& Character)
{
	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	float FloorZ = 0.0f;
	if (Character.CapsuleComponent)
		FloorZ = Character.CapsuleComponent->GetWorldLocation().Z - Character.CapsuleComponent->GetScaledCapsuleHalfHeight();
	const FTransform Anchor = GetPhotoAnchor(View.Location, View.Rotation, CapturedTexture != nullptr,
		PlacementAngleSnap, PhotoRollAngle, FloorZ);
	PlacementAnchor = Anchor;
	PlacementVolume = ToLocalVolume(VolumeInPhoto, Anchor.GetLocalMatrix().Inverse());

	// 겹치는 물체는 배치를 막지 않는다 (놓을 때 잘라내거나 겹친다)
	bCanPlace = !PhotoPieces.IsEmpty() || (CapturedTexture != nullptr && !PhotoBackdropMesh.Vertices.IsEmpty());
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform Box = PlaceBox(PhotoPieces[Index].BoxInPhoto, Anchor);
		UStaticMeshComponent* Preview = PlacementPreviews[Index];
		Preview->GetAttachParent()->SetTransform(Box);
		if (!Preview->GetStaticMesh())
			bCanPlace = false;
	}

	UMaterial* Material = bCanPlace ? ValidPreviewMaterial : BlockedPreviewMaterial;
	for (UStaticMeshComponent* Preview : PlacementPreviews)
		for (int32 Slot = 0; Slot < Preview->GetNumMaterials(); ++Slot)
			if (Preview->GetMaterial(Slot) != Material)
				Preview->SetMaterial(Slot, Material);
}

// 사진 볼륨에 걸치는 발판은 덮어쓰기 면역(#5)만 빼고 전부 잘라낸다. 겹친다는 이유로 배치를 막지 않는다.
//   - 이미 한 번 잘린 발판은 다시 자를 수 없다 (닫힌 볼록 메시만 자를 수 있다). 그대로 두고 조각과 겹친다
//   - 물리로 움직이는 발판(배터리 등)은 자르지 않는다. 잘린 메시는 고정 충돌만 가능해서 그 자리에 멈춰 버린다
//   - 사진 발판이 아닌 액터는 자르지 않는다. 그대로 두고 조각과 겹친다
void APhotoPuzzlePlayerController::FindCutTargets(TArray<APhotoPuzzlePlatform*>& OutTargets) const
{
	FindCutTargetsForVolume(PlacementVolume, nullptr, OutTargets);
}

void APhotoPuzzlePlayerController::FindCutTargetsForVolume(const FFrustumPlanes& Volume,
	const APerspectivePhotoActor* ExcludedOwner, TArray<APhotoPuzzlePlatform*>& OutTargets) const
{
	for (ULevel* Level : GetWorld()->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			auto* Platform = Cast<APhotoPuzzlePlatform>(Actor);
			if (!Platform || GetWorld()->IsPendingDestroy(Platform) || !PhotoProtection::CanOverwrite(Platform) ||
				Platform->HasPhotoCut() || Platform->IsSimulatingPhysics() ||
				(ExcludedOwner && ExcludedOwner->IsTargetActor(Platform)) ||
				!Platform->IntersectsPhotoVolume(Volume))
				continue;
			OutTargets.Add(Platform);
		}
}

void APhotoPuzzlePlayerController::UpdatePerspectivePuzzles(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	UWorld* World = GetWorld();
	if (!World)
		return;

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor))
				continue;
			if (auto* Puzzle = Cast<APerspectivePhotoActor>(Actor))
				Puzzle->TickPendingCapture();
			else if (auto* Pickup = Cast<APhotoPickupActor>(Actor))
				Pickup->TickPendingCapture();
		}

	const bool bMoveInput =
		IsKeyDown(static_cast<int32>(EKeyCode::W)) ||
		IsKeyDown(static_cast<int32>(EKeyCode::A)) ||
		IsKeyDown(static_cast<int32>(EKeyCode::S)) ||
		IsKeyDown(static_cast<int32>(EKeyCode::D)) ||
		IsKeyDown(static_cast<int32>(EKeyCode::Space));
	const bool bPlayerInput = bMoveInput || bPerspectiveLookInputThisFrame;
	bPerspectiveLookInputThisFrame = false;

	constexpr float DefaultEyeZ = 65.0f;
	UCameraComponent* EyeCam = Character.GetEyeCamera();

	if (bRewinding || IsPhotoAiming() || bCapturePending)
	{
		if (AligningPerspective.IsValid())
		{
			AligningPerspective->ResetAlignmentHold();
			AligningPerspective.Reset();
		}
		return;
	}

	// 플레이어가 직접 움직이거나 시점을 돌리면 자동 보정과 유지 타이머를 즉시 해제하고,
	// 필요했던 눈높이 미세 보정도 움직이는 동안 자연스럽게 기본값(65cm)으로 되돌린다.
	// 반대로 가만히 있는 동안에는 눈높이를 건드리지 않아 실체화 직후 화면 변화가 0이 된다.
	if (bPlayerInput)
	{
		if (AligningPerspective.IsValid())
		{
			AligningPerspective->ResetAlignmentHold();
			AligningPerspective.Reset();
		}
		PerspectiveInputCooldown = 0.25f;
		if (EyeCam)
		{
			FVector RelLoc = EyeCam->GetRelativeLocation();
			if (std::abs(RelLoc.Z - DefaultEyeZ) > 0.01f)
			{
				const float RestoreAlpha = 1.0f - std::exp(-10.0f * std::clamp(DeltaTime, 0.0f, 0.1f));
				RelLoc.Z += (DefaultEyeZ - RelLoc.Z) * RestoreAlpha;
				if (std::abs(RelLoc.Z - DefaultEyeZ) <= 0.05f)
					RelLoc.Z = DefaultEyeZ;
				EyeCam->SetRelativeLocation(RelLoc);
			}
		}
		return;
	}

	if (PerspectiveInputCooldown > 0.0f)
	{
		PerspectiveInputCooldown = std::max(0.0f, PerspectiveInputCooldown - DeltaTime);
		return;
	}

	if (!Character.CharacterMovementComponent->IsMovingOnGround())
	{
		if (AligningPerspective.IsValid())
		{
			AligningPerspective->ResetAlignmentHold();
			AligningPerspective.Reset();
		}
		return;
	}

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);

	APerspectivePhotoActor* ActivePuzzle = AligningPerspective.Get();
	if (ActivePuzzle && (World->IsPendingDestroy(ActivePuzzle) || ActivePuzzle->IsMaterialized()))
	{
		AligningPerspective.Reset();
		ActivePuzzle = nullptr;
	}

	if (!ActivePuzzle)
	{
		for (ULevel* Level : World->GetLevels())
		{
			for (AActor* Actor : Level->GetActors())
			{
				auto* Puzzle = Cast<APerspectivePhotoActor>(Actor);
				if (!Puzzle || World->IsPendingDestroy(Puzzle) || Puzzle->IsMaterialized())
					continue;
				if (Puzzle->IsWithinEntryTolerance(View))
				{
					AligningPerspective = Puzzle;
					ActivePuzzle = Puzzle;
					Puzzle->ResetAlignmentHold();
					break;
				}
			}
			if (ActivePuzzle)
				break;
		}
	}

	if (!ActivePuzzle)
		return;

	// 어그러진 진입 상태에서 정확한 목표 시점(ViewpointRoot)으로 부드럽게 보정 모션을 수행한다
	Character.CharacterMovementComponent->StopMovementImmediately();
	const FTransform Target = ActivePuzzle->GetTargetViewTransform();
	const FRotator TargetRot = Target.Rotation.ToFRotator();
	const FVector CapPos = Character.CapsuleComponent->GetWorldLocation();
	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	const float Alpha = 1.0f - std::exp(-std::max(ActivePuzzle->SnapLerpSpeed, 1.0f) * Dt);

	const float NextX = CapPos.X + (Target.Location.X - CapPos.X) * Alpha;
	const float NextY = CapPos.Y + (Target.Location.Y - CapPos.Y) * Alpha;
	ControlRotation = FRotator(
		LerpAngle(ControlRotation.Pitch, TargetRot.Pitch, Alpha),
		LerpAngle(ControlRotation.Yaw, TargetRot.Yaw, Alpha),
		0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(
		FVector(NextX, NextY, CapPos.Z), FRotator(0.0f, ControlRotation.Yaw, 0.0f), false);

	if (EyeCam)
	{
		const float DesiredRelZ = std::clamp(Target.Location.Z - CapPos.Z,
			DefaultEyeZ - ActivePuzzle->HeightTolerance, DefaultEyeZ + ActivePuzzle->HeightTolerance);
		FVector RelLoc = EyeCam->GetRelativeLocation();
		RelLoc.Z += (DesiredRelZ - RelLoc.Z) * Alpha;
		EyeCam->SetRelativeLocation(RelLoc);
	}

	// 보정이 완료되어 0 오차로 딱 맞물렸는지 검사 후, 정확한 값으로 고정하고 가만히 유지 시간을 센다
	Character.CalcCamera(0.0f, View);
	if (!ActivePuzzle->IsExactlyAligned(View))
		return;

	ControlRotation = FRotator(TargetRot.Pitch, TargetRot.Yaw, 0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(
		FVector(Target.Location.X, Target.Location.Y, CapPos.Z), FRotator(0.0f, TargetRot.Yaw, 0.0f), false);
	if (EyeCam)
		EyeCam->SetRelativeLocation(FVector(0.0f, 0.0f, Target.Location.Z - CapPos.Z));

	if (ActivePuzzle->AdvanceAlignmentHold(DeltaTime))
	{
		MaterializePerspectivePhoto(*ActivePuzzle);
		AligningPerspective.Reset();
	}
}

void APhotoPuzzlePlayerController::MaterializePerspectivePhoto(APerspectivePhotoActor& Puzzle)
{
	if (Puzzle.IsMaterialized())
		return;

	UWorld& World = *GetWorld();
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
	TArray<TWeakObjectPtr<AActor>> Spawned;

	if (Puzzle.bCutWorldInFrustum)
	{
		const FFrustumPlanes CutVolume = Puzzle.BuildWorldCutVolume();
		TArray<APhotoPuzzlePlatform*> Targets;
		FindCutTargetsForVolume(CutVolume, &Puzzle, Targets);

		FPhotoWorldChanges Changes;
		for (APhotoPuzzlePlatform* Target : Targets)
		{
			if (!Changes.PrepareCut(*Target, CutVolume))
				KRS_LOG(Warning, "[PerspectivePhoto] Could not cut {} - left in place", Target->GetName());
		}

		if (Changes.Num() > 0 && !Changes.Apply(World, CutTargets, Spawned))
		{
			KRS_LOG(Warning, "[PerspectivePhoto] Frustum cut failed for {}", Puzzle.GetName());
			return;
		}

		for (ULevel* Level : World.GetLevels())
			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor || World.IsPendingDestroy(Actor) || Actor == &Puzzle ||
					Puzzle.IsTargetActor(Actor) || Cast<APhotoPuzzleBackdrop>(Actor))
					continue;
				if (!PhotoProtection::CanOverwrite(Actor) && VolumeMayIntersectActorMeshes(CutVolume, *Actor))
					PhotoProtection::TriggerBlockedEffect(Actor);
			}
	}

	Puzzle.SetMaterialized(true);
	PushPhotoEvent(std::move(Spawned), std::move(CutTargets), nullptr, &Puzzle);
	KRS_LOG(Info, "[PerspectivePhoto] Materialized {} (cut {} targets)", Puzzle.GetName(), CutTargets.Num());
}

void APhotoPuzzlePlayerController::PlacePhoto()
{
	// 찍은 사진과 처음 가진 다리 사진 모두 같은 경로로 놓는다:
	// 사진 볼륨에 걸치는 발판의 볼륨 안쪽을 잘라내고, 그 자리에 사진 속 조각을 생성한다
	UWorld& World = *GetWorld();
	FPhotoWorldChanges Changes;
	TArray<APhotoPuzzlePlatform*> Targets;
	FindCutTargets(Targets);
	int32 CutCount = 0;
	for (APhotoPuzzlePlatform* Target : Targets)
	{
		// 자를 수 없는 모양이면 배치를 막지 않고 그대로 두어 조각과 겹친다
		if (Changes.PrepareCut(*Target, PlacementVolume))
			++CutCount;
		else
			KRS_LOG(Warning, "[PhotoPuzzle] Could not cut {} - left in place", Target->GetName());
	}

	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	bool bPrepared = true;
	for (int32 Index = 0; bPrepared && Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
		bPrepared = Changes.PreparePiece(World, PhotoPieces[Index], Box);
	}
	if (!bPrepared || !Changes.Apply(World, CutTargets, Spawned))
	{
		PlacementStatus = "Placement failed - photo kept";
		KRS_LOG(Warning, "[PhotoPuzzle] {}", PlacementStatus);
		return;
	}

	// 찍었을 때의 순수 배경을 Far 평면 배경판으로 월드에 남긴다 (충돌 없음, Rewind 시 자동 제거)
	TSharedPtr<UTexture2D> BgTex = BackdropTexture ? BackdropTexture : CapturedTexture;
	if (BgTex && !PhotoBackdropMesh.Vertices.IsEmpty())
	{
		if (auto* Backdrop = World.SpawnActor<APhotoPuzzleBackdrop>())
		{
			if (USceneComponent* Root = Backdrop->GetRootComponent())
				Root->SetTransform(PlacementAnchor);
			if (Backdrop->InitializeBackdrop(PhotoBackdropMesh, std::move(BgTex)))
				Spawned.Add(Backdrop);
			else
				World.DestroyActor(Backdrop);
		}
	}

	// 배치 볼륨과 겹치는 보호(덮어쓰기 면역) 오브젝트에 보호막 이펙트 재생
	for (ULevel* Level : World.GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World.IsPendingDestroy(Actor) || Cast<APhotoPuzzleBackdrop>(Actor))
				continue;
			if (!PhotoProtection::CanOverwrite(Actor) && VolumeMayIntersectActorMeshes(PlacementVolume, *Actor))
				PhotoProtection::TriggerBlockedEffect(Actor);
		}

	PushPhotoEvent(std::move(Spawned), std::move(CutTargets));
	bPhotoUsed = true;
	SetPhotoHeld(false);
	KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces and cut {} targets", PhotoPieces.Num(), CutCount);
}

bool APhotoPuzzlePlayerController::StartAutoRewind()
{
	if (!bRewindEnabled || RewindSamples.Num() < 2)
		return false;
	const float MinTime = RewindSamples[0].Time;
	const float Base = bHasGroundedSample ? LastGroundedTime : std::max(MinTime, RecordTime - 1.5f);
	return StartRewind(true, std::clamp(Base - 0.25f, MinTime, RecordTime));
}

void APhotoPuzzlePlayerController::SetRewindEnabled(bool bInEnabled)
{
	bRewindEnabled = bInEnabled;
	if (!bRewindEnabled && bRewinding)
		StopRewind();
}

void APhotoPuzzlePlayerController::PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned,
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets, APhotoPickupActor* PickedUpPhoto,
	APerspectivePhotoActor* MaterializedPerspective)
{
	FRewindPhotoEvent& Ev = RewindEvents.Emplace_GetRef();
	Ev.Time = RecordTime;
	Ev.Spawned = std::move(Spawned);
	Ev.CutTargets = std::move(CutTargets);
	Ev.PickedUpPhoto = PickedUpPhoto;
	Ev.MaterializedPerspective = MaterializedPerspective;
	Ev.Pieces = PhotoPieces;
	Ev.Volume = VolumeInPhoto;
	Ev.PhotoToClip = PhotoToClip;
	Ev.BackdropMesh = PhotoBackdropMesh;
	Ev.Texture = CapturedTexture;
	Ev.StarterImagePath = StarterPhotoImagePath;
	Ev.BackdropTexture = BackdropTexture;
	if (PhotoImage)
		Ev.ImageSize = PhotoImage->GetThumbnailSize();
	Ev.Status = CaptureStatus;
	Ev.bHasPhoto = bHasPhoto;
	Ev.bHeld = IsPhotoHeld();
	Ev.bUsed = bPhotoUsed;
}

void APhotoPuzzlePlayerController::ApplyPhotoEvent(const FRewindPhotoEvent& Ev)
{
	for (const auto& ActorPtr : Ev.Spawned)
		if (AActor* Actor = ActorPtr.Get(); Actor && !GetWorld()->IsPendingDestroy(Actor))
			GetWorld()->DestroyActor(Actor);
	if (APhotoPickupActor* Picked = Ev.PickedUpPhoto.Get(); Picked && !GetWorld()->IsPendingDestroy(Picked))
		Picked->SetPickedUp(false);
	if (APerspectivePhotoActor* Perspective = Ev.MaterializedPerspective.Get();
		Perspective && !GetWorld()->IsPendingDestroy(Perspective))
		Perspective->SetMaterialized(false);

	for (const auto& TargetPtr : Ev.CutTargets)
		if (APhotoPuzzlePlatform* Target = TargetPtr.Get(); Target && !GetWorld()->IsPendingDestroy(Target))
			Target->UndoPhotoCut();

	VolumeInPhoto = Ev.Volume;
	PhotoToClip = Ev.PhotoToClip;
	PhotoBackdropMesh = Ev.BackdropMesh;
	PlacementStatus.clear();
	PhotoPieces = Ev.Pieces;
	CapturedTexture = Ev.Texture;
	StarterPhotoImagePath = Ev.StarterImagePath;
	BackdropTexture = Ev.BackdropTexture ? Ev.BackdropTexture : Ev.Texture;
	++CaptureGeneration;
	bBackdropCapturePending = false;
	CaptureStatus = Ev.Status;
	bHasPhoto = Ev.bHasPhoto;
	HoldState = (Ev.bHeld && !HeldActor.IsValid()) ? EPhotoHoldState::Ready : EPhotoHoldState::None;
	AimBlendAlpha = 0.0f;
	PhotoRollAngle = 0.0f;
	bPlaceHolding = false;
	PlaceHoldTime = 0.0f;
	bPhotoUsed = Ev.bUsed;
	bPhotoPreviewDirty = true;
	if (IsPhotoHeld() && !HeldActor.IsValid())
		HeldState = EHeldObjectState::Photo;
	else if (HeldState == EHeldObjectState::Photo && !IsPhotoHeld())
		HeldState = HeldActor.IsValid() ? EHeldObjectState::Item : EHeldObjectState::None;

	if (CapturedTexture)
	{
		const float Aspect = Ev.ImageSize.Y > 1.0f ? (Ev.ImageSize.X / Ev.ImageSize.Y) : (300.0f / 188.0f);
		UpdateHeldPhotoVisual(CapturedTexture.get(), Aspect);
		if (PhotoImage)
		{
			PhotoImage->SetTexture(CapturedTexture.get());
			PhotoImage->SetThumbnailSize(Ev.ImageSize);
			PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
		}
	}
	else if (bHasPhoto)
	{
		const FString Path = StarterPhotoImagePath.empty() ? GetBridgePhoto().ImagePath : StarterPhotoImagePath;
		UTexture2D* StarterTex = UAssetManager::Get().LoadTexture(Path, false);
		UpdateHeldPhotoVisual(StarterTex, 300.0f / 188.0f);
		if (PhotoImage)
		{
			PhotoImage->TexturePath = Path;
			PhotoImage->OnLoaded();
			PhotoImage->SetThumbnailSize(FVector2(300.0f, 188.0f));
			PhotoImage->SetMeshOverlay({}, FMatrix());
		}
	}
	else
	{
		UpdateHeldPhotoVisual(nullptr, 300.0f / 188.0f);
	}
}

void APhotoPuzzlePlayerController::CaptureInteractables(TArray<FRewindInteractableState>& OutStates) const
{
	OutStates.Reset();
	UWorld* World = GetWorld();
	if (!World)
		return;

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor))
				continue;
			const UInteractableComponent* Interactable = PhotoInteraction::Find(Actor);
			if (!Interactable)
				continue;
			const auto* Pickup = Cast<APhotoPickupActor>(Actor);
			OutStates.Add({
				Actor,
				Actor->GetActorLocation(),
				Actor->GetActorRotation(),
				Interactable->IsHeld(),
				Pickup ? Pickup->IsPickedUp() : false
			});
		}
}

void APhotoPuzzlePlayerController::SetAllInteractablesRewindSuspended(bool bSuspended)
{
	UWorld* World = GetWorld();
	if (!World)
		return;

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor) || Cast<APhotoPickupActor>(Actor))
				continue;
			if (UInteractableComponent* Interactable = PhotoInteraction::Find(Actor))
				Interactable->SetRewindSuspended(bSuspended);
		}
}

void APhotoPuzzlePlayerController::RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const bool bGrounded = Character.CharacterMovementComponent->IsMovingOnGround();
	if (RewindSamples.IsEmpty())
	{
		FRewindSample& Initial = RewindSamples.Emplace_GetRef();
		Initial.Time = 0.0f;
		Initial.Location = Character.GetActorLocation();
		Initial.ControlRotation = ControlRotation;
		Initial.bGrounded = bGrounded;
		CaptureInteractables(Initial.Interactables);
		if (bGrounded) { LastGroundedTime = 0.0f; bHasGroundedSample = true; }
		return;
	}

	RecordTime += DeltaTime;
	SampleAccum += DeltaTime;
	if (bGrounded) { LastGroundedTime = RecordTime; bHasGroundedSample = true; }

	if (SampleAccum < RewindSampleInterval)
		return;
	SampleAccum = std::fmod(SampleAccum, RewindSampleInterval);

	FRewindSample& Sample = RewindSamples.Emplace_GetRef();
	Sample.Time = RecordTime;
	Sample.Location = Character.GetActorLocation();
	Sample.ControlRotation = ControlRotation;
	Sample.bGrounded = bGrounded;
	CaptureInteractables(Sample.Interactables);

	if (RewindSamples.Num() > MaxRewindSamples)
	{
		RewindSamples.RemoveAt(0, RewindSamples.Num() - MaxRewindSamples);
		int32 Drop = 0;
		while (Drop < RewindEvents.Num() && RewindEvents[Drop].Time < RewindSamples[0].Time)
			++Drop;
		if (Drop > 0)
			RewindEvents.RemoveAt(0, Drop);
	}
}

bool APhotoPuzzlePlayerController::StartRewind(bool bAuto, float TargetTime)
{
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bRewindEnabled || !Character || RewindSamples.IsEmpty())
		return false;

	if (bRewinding)
	{
		if (!bAuto) bAutoRewind = false;
		return true;
	}

	if (RecordTime - RewindSamples[RewindSamples.Num() - 1].Time > 0.001f)
	{
		FRewindSample& Tail = RewindSamples.Emplace_GetRef();
		Tail.Time = RecordTime;
		Tail.Location = Character->GetActorLocation();
		Tail.ControlRotation = ControlRotation;
		Tail.bGrounded = Character->CharacterMovementComponent->IsMovingOnGround();
		CaptureInteractables(Tail.Interactables);
	}
	if (RewindSamples.Num() < 2)
		return false;

	if (bCapturePending)
	{
		if (PhotoModifier.IsValid())
			PhotoModifier->CancelCapture();
		PendingCapture.reset();
		bCapturePending = false;
	}
	bPlaceHolding = false;
	PlaceHoldTime = 0.0f;
	if (AligningPerspective.IsValid())
	{
		AligningPerspective->ResetAlignmentHold();
		AligningPerspective.Reset();
	}
	PerspectiveInputCooldown = 0.0f;
	bPerspectiveLookInputThisFrame = false;
	if (UCameraComponent* EyeCam = Character->GetEyeCamera())
		EyeCam->SetRelativeLocation(FVector(0.0f, 0.0f, 65.0f));
	ClearInteractionFocus();
	SetAllInteractablesRewindSuspended(true);

	bRewinding = true;
	bAutoRewind = bAuto;
	RewindTime = RecordTime;
	RewindTargetTime = std::clamp(TargetTime, RewindSamples[0].Time, RecordTime);
	RewindHoldTime = 0.0f;

	SetIgnoreMoveInput(true);
	SetIgnoreLookInput(true);
	Character->CharacterMovementComponent->StopMovementImmediately();
	Character->CharacterMovementComponent->SetComponentTickEnabled(false);
	return true;
}

void APhotoPuzzlePlayerController::TickRewind(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	RewindHoldTime += Dt;
	const float Speed = bAutoRewind ? 2.2f : std::min(5.0f, 1.5f + RewindHoldTime * 1.4f);
	const float MinTime = RewindSamples[0].Time;
	const float StopLimit = bAutoRewind ? std::max(MinTime, RewindTargetTime) : MinTime;

	RewindTime = std::max(StopLimit, RewindTime - Dt * Speed);
	const bool bAtStart = RewindTime <= MinTime + 1e-4f;

	while (!RewindEvents.IsEmpty() &&
		(bAtStart ? RewindEvents[RewindEvents.Num() - 1].Time >= RewindTime
		          : RewindEvents[RewindEvents.Num() - 1].Time > RewindTime))
	{
		FRewindPhotoEvent Ev = std::move(RewindEvents[RewindEvents.Num() - 1]);
		RewindEvents.Pop();
		ApplyPhotoEvent(Ev);
	}

	int32 Hi = RewindSamples.Num() - 1;
	while (Hi > 0 && RewindSamples[Hi - 1].Time >= RewindTime)
		--Hi;
	const int32 Lo = std::max(0, Hi - 1);
	const FRewindSample& A = RewindSamples[Lo];
	const FRewindSample& B = RewindSamples[Hi];
	const float Span = B.Time - A.Time;
	const float Alpha = (Lo != Hi && Span > 1e-5f) ? std::clamp((RewindTime - A.Time) / Span, 0.0f, 1.0f) : 0.0f;

	const FVector Loc = A.Location + (B.Location - A.Location) * Alpha;
	ControlRotation = FRotator(
		LerpAngle(A.ControlRotation.Pitch, B.ControlRotation.Pitch, Alpha),
		LerpAngle(A.ControlRotation.Yaw, B.ControlRotation.Yaw, Alpha), 0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(Loc, FRotator(0.0f, ControlRotation.Yaw, 0.0f), false);

	// 모든 상호작용 액터의 궤적(위치·회전·소지·픽업 상태)을 샘플 A~B 사이로 부드럽게 역재생한다
	AActor* RewoundHeldActor = nullptr;
	UWorld* World = GetWorld();
	for (int32 Index = 0; Index < A.Interactables.Num(); ++Index)
	{
		const FRewindInteractableState& SA = A.Interactables[Index];
		AActor* Actor = SA.Actor.Get();
		if (!Actor || !World || World->IsPendingDestroy(Actor))
			continue;

		const FRewindInteractableState* SB = nullptr;
		if (Index < B.Interactables.Num() && B.Interactables[Index].Actor.Get() == Actor)
		{
			SB = &B.Interactables[Index];
		}
		else
		{
			for (const FRewindInteractableState& Candidate : B.Interactables)
				if (Candidate.Actor.Get() == Actor)
				{
					SB = &Candidate;
					break;
				}
		}

		const FRewindInteractableState& Discrete = (SB && Alpha >= 0.5f) ? *SB : SA;
		if (USceneComponent* Root = Actor->GetRootComponent())
		{
			const FVector ItemLoc = SB ? (SA.Location + (SB->Location - SA.Location) * Alpha) : SA.Location;
			const FRotator ItemRot = SB
				? FRotator(
					LerpAngle(SA.Rotation.Pitch, SB->Rotation.Pitch, Alpha),
					LerpAngle(SA.Rotation.Yaw, SB->Rotation.Yaw, Alpha),
					LerpAngle(SA.Rotation.Roll, SB->Rotation.Roll, Alpha))
				: SA.Rotation;
			Root->SetWorldLocationAndRotation(ItemLoc, ItemRot, false);
		}

		if (auto* Pickup = Cast<APhotoPickupActor>(Actor))
		{
			Pickup->SetPickedUp(Discrete.bPickedUp);
		}
		else if (UInteractableComponent* Interactable = PhotoInteraction::Find(Actor))
		{
			Interactable->SyncHeldStateFromRewind(Discrete.bHeld);
			if (Discrete.bHeld)
				RewoundHeldActor = Actor;
		}
	}

	HeldActor = RewoundHeldActor;
	if (RewoundHeldActor)
	{
		HeldState = EHeldObjectState::Item;
		HoldState = EPhotoHoldState::None;
		AimBlendAlpha = 0.0f;
		PhotoRollAngle = 0.0f;
		bPlaceHolding = false;
		PlaceHoldTime = 0.0f;
	}
	else
	{
		HeldState = IsPhotoHeld() ? EHeldObjectState::Photo : EHeldObjectState::None;
	}

	if (HeldPhotoFrameMesh)
		HeldPhotoFrameMesh->SetVisibility(false);
	if (HeldPhotoPictureMesh)
		HeldPhotoPictureMesh->SetVisibility(false);

	if (auto* PCM = GetCameraManager())
		PCM->VignetteIntensity += (0.55f - PCM->VignetteIntensity) * std::min(1.0f, Dt * 10.0f);

	if (PhotoHUD)
	{
		PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		char Buf[64];
		if (bAutoRewind)
			std::snprintf(Buf, sizeof(Buf), "<< AUTO REWIND");
		else
			std::snprintf(Buf, sizeof(Buf), "<< REWIND  %.1fx     Release R to resume", Speed);
		PhotoPrompt->SetText(Buf);
	}

	if (bAutoRewind && RewindTime <= StopLimit)
		StopRewind();
}

void APhotoPuzzlePlayerController::StopRewind()
{
	if (!bRewinding)
		return;

	int32 Keep = RewindSamples.Num();
	while (Keep > 1 && RewindSamples[Keep - 1].Time > RewindTime)
		--Keep;
	RewindSamples.SetNum(Keep);

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	const bool bGrounded = !RewindSamples.IsEmpty() && RewindSamples[RewindSamples.Num() - 1].bGrounded;
	if (Character && (RewindSamples.IsEmpty() || std::fabs(RewindSamples[RewindSamples.Num() - 1].Time - RewindTime) > 0.001f))
	{
		FRewindSample& EndSample = RewindSamples.Emplace_GetRef();
		EndSample.Time = RewindTime;
		EndSample.Location = Character->GetActorLocation();
		EndSample.ControlRotation = ControlRotation;
		EndSample.bGrounded = bGrounded;
		CaptureInteractables(EndSample.Interactables);
	}

	RecordTime = RewindTime;
	SampleAccum = 0.0f;
	bHasGroundedSample = false;
	for (int32 i = RewindSamples.Num() - 1; i >= 0; --i)
	{
		if (RewindSamples[i].bGrounded) { LastGroundedTime = RewindSamples[i].Time; bHasGroundedSample = true; break; }
	}

	bRewinding = false;
	bAutoRewind = false;
	SetIgnoreMoveInput(false);
	SetIgnoreLookInput(false);
	SetAllInteractablesRewindSuspended(false);
	if (Character)
	{
		Character->CharacterMovementComponent->StopMovementImmediately();
		Character->CharacterMovementComponent->SetMovementMode(bGrounded ? ECharacterMovementMode::Walking : ECharacterMovementMode::Falling);
		Character->CharacterMovementComponent->SetComponentTickEnabled(true);
	}
	if (auto* PCM = GetCameraManager())
		PCM->VignetteIntensity = 0.0f;
	if (bPhotoPreviewDirty)
	{
		RebuildPreviews();
		bPhotoPreviewDirty = false;
	}
}

void APhotoPuzzlePlayerController::ResetFrameInput()
{
	Super::ResetFrameInput();
	if (bRewinding && !bAutoRewind && !IsKeyDown(static_cast<int32>(EKeyCode::R)))
		StopRewind();
	if (bPlaceHolding && !IsKeyDown(static_cast<int32>(EKeyCode::LButton)))
	{
		bPlaceHolding = false;
		PlaceHoldTime = 0.0f;
	}
}

void APhotoPuzzlePlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (PendingCapture)
		FinishPhotoCapture();
	if (PhotoFrame)
		PhotoFrame->UpdateShutter(DeltaTime);
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (bRewinding && Character)
	{
		bPlaceHolding = false;
		PlaceHoldTime = 0.0f;
		for (UStaticMeshComponent* Preview : PlacementPreviews)
			Preview->SetVisibility(false);
		TickRewind(*Character, DeltaTime);
		return;
	}
	if (Character)
	{
		RecordRewindSample(*Character, DeltaTime);
		UpdateInteractionFocus(*Character);
		if (HeldState == EHeldObjectState::Item)
			UpdateHeldItem(*Character, DeltaTime);
		UpdatePerspectivePuzzles(*Character, DeltaTime);
	}

	// Ready(3D 손에 들기) <-> Aiming(중앙 카메라 영역 배치 조준) 보간
	constexpr float AimTransitionDuration = 0.16f;
	const float TargetAimAlpha = IsPhotoAiming() ? 1.0f : 0.0f;
	const float BlendStep = DeltaTime / AimTransitionDuration;
	if (AimBlendAlpha < TargetAimAlpha)
		AimBlendAlpha = std::min(TargetAimAlpha, AimBlendAlpha + BlendStep);
	else if (AimBlendAlpha > TargetAimAlpha)
		AimBlendAlpha = std::max(TargetAimAlpha, AimBlendAlpha - BlendStep);

	// Aiming 상태에서 좌클릭 길게 눌러 배치
	if (bPlaceHolding)
	{
		if (!IsPhotoAiming() || !Character || !IsKeyDown(static_cast<int32>(EKeyCode::LButton)))
		{
			bPlaceHolding = false;
			PlaceHoldTime = 0.0f;
		}
		else
		{
			PlaceHoldTime += DeltaTime;
			const float RequiredDuration = std::max(PlaceHoldDuration, 0.05f);
			if (PlaceHoldTime >= RequiredDuration)
			{
				bPlaceHolding = false;
				PlaceHoldTime = 0.0f;
				PlacementStatus.clear();
				UpdatePlacement(*Character);
				if (bCanPlace)
					PlacePhoto();
			}
		}
	}

	const bool bHeld = IsPhotoHeld() && HeldState == EHeldObjectState::Photo && Character;
	const bool bAiming = bHeld && IsPhotoAiming();
	const bool bShow3DPhotoCard = bHeld && !bAiming && AimBlendAlpha <= 0.01f;
	if (bShow3DPhotoCard)
		UpdateHeldPhotoTransform(*Character);
	if (bAiming)
		UpdatePlacement(*Character);
	for (UStaticMeshComponent* Preview : PlacementPreviews)
		Preview->SetVisibility(bAiming);
	if (HeldPhotoFrameMesh)
		HeldPhotoFrameMesh->SetVisibility(bShow3DPhotoCard);
	if (HeldPhotoPictureMesh)
		HeldPhotoPictureMesh->SetVisibility(bShow3DPhotoCard);

	if (!PhotoHUD)
		return;

	PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	PhotoFrame->bShowCaptureFrame = HeldState == EHeldObjectState::None;
	PhotoFrame->bShowCrosshair = !bAiming;
	PhotoFrame->bInteractFocused = !bAiming && FocusedInteractable.IsValid();
	PhotoImage->Visibility = static_cast<int32>((bHeld && !bShow3DPhotoCard) ? EUIVisibility::HitTestInvisible : EUIVisibility::Hidden);
	const float HoldProgress = bPlaceHolding ? std::clamp(PlaceHoldTime / std::max(PlaceHoldDuration, 0.05f), 0.0f, 1.0f) : 0.0f;
	PhotoImage->SetPlacementVisual(AimBlendAlpha, PhotoRollAngle, HoldProgress);

	if (bCapturePending)
	{
		PhotoPrompt->SetText("Taking photo...");
	}
	else if (bHeld && PhotoPieces.IsEmpty() && (!CapturedTexture || PhotoBackdropMesh.Vertices.IsEmpty()))
	{
		PhotoPrompt->SetText("No captured geometry     [Q / RMB] Put photo away");
	}
	else if (bHeld && !PlacementStatus.empty())
	{
		PhotoPrompt->SetText(PlacementStatus + "     [Q / RMB] Put photo away");
	}
	else if (bAiming && bCanPlace)
	{
		PhotoPrompt->SetText("Hold LMB  Place photo     Wheel  Rotate     RMB  Lower     G  Mesh     Q  Put away");
	}
	else if (bAiming)
	{
		PhotoPrompt->SetText("Placement blocked     Wheel  Rotate     RMB  Lower     G  Mesh     Q  Put away");
	}
	else if (FocusedInteractable.IsValid())
	{
		FString Prompt = FocusedInteractable->GetInteractPrompt();
		if (bHeld)
			Prompt += "     [LMB] Aim photo     [Q / RMB] Put photo away";
		else if (bHasPhoto && !bPhotoUsed)
			Prompt += "     [Q / RMB] Hold photo     [F] Take photo";
		else
			Prompt += "     [F] Take photo     Hold R  Rewind";
		PhotoPrompt->SetText(Prompt);
	}
	else if (HeldState == EHeldObjectState::Item && HeldActor.IsValid())
	{
		const UInteractableComponent* HeldInteractable = PhotoInteraction::Find(HeldActor.Get());
		const FString Name = HeldInteractable ? HeldInteractable->DisplayName : "Object";
		PhotoPrompt->SetText("[E] Drop " + Name + "     Hold R  Rewind");
	}
	else if (bHeld)
	{
		PhotoPrompt->SetText("[LMB] Bring photo to camera     [G] Show capture mesh     [Q / RMB] Put photo away");
	}
	else if (bPhotoUsed)
	{
		PhotoPrompt->SetText("Cross to the exit     [F] Take another photo     Hold R  Rewind");
	}
	else if (bHasPhoto)
	{
		if (!CaptureStatus.empty())
			PhotoPrompt->SetText(CaptureStatus + "     [Q / RMB] Hold photo     [F] Take photo     [H] Aspect     Hold R  Rewind");
		else
			PhotoPrompt->SetText("[Q / RMB] Hold photo     [F] Take photo     [H] Aspect     Hold R  Rewind");
	}
	else if (!CaptureStatus.empty())
	{
		PhotoPrompt->SetText(CaptureStatus + "     [F] Take photo     [H] Aspect     Hold R  Rewind");
	}
	else
	{
		PhotoPrompt->SetText("Look at an object and press [E]     [F] Take photo     [H] Aspect     Hold R  Rewind");
	}
}

void APhotoPuzzlePlayerController::InputAxis(EGameInputAxis Axis, float Delta)
{
	Super::InputAxis(Axis, Delta);
	if ((Axis == EGameInputAxis::MouseX || Axis == EGameInputAxis::MouseY) && std::abs(Delta) > 0.01f)
		bPerspectiveLookInputThisFrame = true;
	if (Axis == EGameInputAxis::MouseWheel && Delta != 0.0f && IsPhotoAiming() && !bRewinding && !GetWorld()->IsPaused())
	{
		constexpr float WheelNotch = 120.0f;
		PhotoRollAngle += (Delta / WheelNotch) * PhotoRotateStepDeg;
	}
}

void APhotoPuzzlePlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	const bool bPressed = bDown && !IsKeyDown(Key);
	const bool bReleased = !bDown && IsKeyDown(Key);
	Super::InputKey(Key, bDown, ViewportPosition);

	if (Key == static_cast<int32>(EKeyCode::R))
	{
		if (bPressed && !GetWorld()->IsPaused() && !RewindSamples.IsEmpty())
			StartRewind(false, RewindSamples[0].Time);
		else if (bReleased && !bAutoRewind)
			StopRewind();
		return;
	}

	if (Key == static_cast<int32>(EKeyCode::LButton) && bReleased)
	{
		bPlaceHolding = false;
		PlaceHoldTime = 0.0f;
		return;
	}

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bPressed || !Character || GetWorld()->IsPaused() || bRewinding)
		return;

	const bool bHeld = IsPhotoHeld();
	if (Key == static_cast<int32>(EKeyCode::Space))
	{
		Character->Jump();
	}
	else if (Key == static_cast<int32>(EKeyCode::E) && !bCapturePending && !IsPhotoAiming())
	{
		if (HeldState == EHeldObjectState::Item)
		{
			DropHeldItem(*Character);
		}
		else if (FocusedInteractable.IsValid())
		{
			if (AActor* Target = FocusedInteractable->GetOwner())
				TryPickUp(*Character, *Target, *FocusedInteractable);
		}
	}
	else if (Key == static_cast<int32>(EKeyCode::Q) &&
		HeldState != EHeldObjectState::Item && bHasPhoto && !bPhotoUsed && !bCapturePending && !bBackdropCapturePending)
	{
		SetPhotoHeld(!bHeld);
	}
	else if (Key == static_cast<int32>(EKeyCode::G) && bHeld && CapturedTexture && PhotoImage)
	{
		PhotoImage->ToggleMeshOverlay();
	}
	else if (Key == static_cast<int32>(EKeyCode::H) && HeldState == EHeldObjectState::None && !bCapturePending && PhotoFrame)
	{
		PhotoFrame->FilmAspect = PhotoFrame->FilmAspect == FPhotoCameraState::FilmAspect ?
			FPhotoCameraState::HalfFrameAspect : FPhotoCameraState::FilmAspect;
	}
	else if (Key == static_cast<int32>(EKeyCode::F) && HeldState == EHeldObjectState::None && !bCapturePending && !bBackdropCapturePending)
	{
		auto* CameraManager = GetCameraManager();
		// 셔터 연출이 남아 있으면 끝날 때까지 재촬영하지 않는다
		if (!CameraManager || CameraManager->GetViewTarget().Target.Get() != Character || CameraManager->IsBlending() ||
			(PhotoFrame && PhotoFrame->IsShutterPlaying()))
			return;
		if (!PhotoModifier.IsValid())
		{
			auto* Modifier = NewObject<UCameraModifier_Photo>(CameraManager);
			CameraManager->AddCameraModifier(Modifier);
			PhotoModifier = Modifier;
		}
		bCapturePending = true;
		const float Aspect = PhotoFrame ? PhotoFrame->FilmAspect : FPhotoCameraState::FilmAspect;
		PhotoModifier->RequestPuzzleCapture(Aspect, [this](UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame) {
			OnPhotoCaptured(Texture, View, Frame);
		});
	}
	else if (Key == static_cast<int32>(EKeyCode::LButton) && bHeld)
	{
		PlacementStatus.clear();
		if (HoldState == EPhotoHoldState::Ready)
		{
			HoldState = EPhotoHoldState::Aiming;
			bPlaceHolding = false;
			PlaceHoldTime = 0.0f;
			if (bPhotoPreviewDirty)
			{
				RebuildPreviews();
				bPhotoPreviewDirty = false;
			}
		}
		else if (HoldState == EPhotoHoldState::Aiming)
		{
			bPlaceHolding = true;
			PlaceHoldTime = 0.0f;
		}
	}
	else if (Key == static_cast<int32>(EKeyCode::RButton))
	{
		if (HoldState == EPhotoHoldState::Aiming)
		{
			HoldState = EPhotoHoldState::Ready;
			bPlaceHolding = false;
			PlaceHoldTime = 0.0f;
			PhotoRollAngle = 0.0f;
		}
		else if (HeldState != EHeldObjectState::Item && bHasPhoto && !bPhotoUsed && !bCapturePending && !bBackdropCapturePending)
		{
			SetPhotoHeld(!bHeld);
		}
	}
}

APhotoPuzzleGameMode::APhotoPuzzleGameMode()
{
	DefaultPawnClass = APhotoPuzzleCharacter::StaticClass();
	PlayerControllerClass = APhotoPuzzlePlayerController::StaticClass();
}

APhotoPuzzlePlatform::APhotoPuzzlePlatform()
{
	Box = CreateDefaultSubobject<UBoxComponent>("PlatformBox");
	SetRootComponent(Box);
	Box->SetMobility(EComponentMobility::Static);
	Box->SetCollisionProfileName(FName("BlockAll"));
	Box->bGenerateOverlapEvents = false;

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>("PlatformMesh");
	Mesh->SetupAttachment(Box);
	Mesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	Mesh->SetCollisionProfileName(FName("NoCollision"));
}

APhotoPuzzlePlatform::~APhotoPuzzlePlatform() = default;

const UStaticMeshComponent& APhotoPuzzlePlatform::GetMesh() const
{
	return PhotoResultComponent ? *PhotoResultComponent : *Mesh;
}

bool APhotoPuzzlePlatform::IntersectsPhotoVolume(const FFrustumPlanes& WorldVolume) const
{
	if (bPhotoCut && !PhotoResultComponent)
		return false;
	const UStaticMeshComponent* Previous = PhotoCutState && PhotoCutState->PreviousComponent ?
		PhotoCutState->PreviousComponent : Mesh;
	const UStaticMeshComponent& Source = bPhotoCut ? *Previous : GetMesh();
	if (!Source.GetStaticMesh() || (!bPhotoCut && !GetMesh().IsShown(true) && !Box->IsQueryCollisionEnabled()))
		return false;

	if (!VolumeMayIntersectBounds(WorldVolume, Source))
		return false;

	const FFrustumPlanes Local = ToLocalVolume(WorldVolume, Source.GetWorldMatrix());
	const FStaticMeshData& Data = Source.GetStaticMesh()->GetMeshData();
	if (!bPhotoCut)
		return TestClosedConvexMeshVolume(Data, Local.Planes, CaptureClipTolerance) != EMeshClipResult::Empty;

	// The remaining solid is the source intersected with the outside of at least one old plane.
	FPlane TestPlanes[7];
	std::copy_n(Local.Planes, 6, TestPlanes);
	for (const FPlane& Previous : PreviousCutPlanes.Planes)
	{
		TestPlanes[6] = {-Previous.Normal, -Previous.Distance};
		if (TestClosedConvexMeshVolume(Data, TestPlanes, CaptureClipTolerance) != EMeshClipResult::Empty)
			return true;
	}
	return false;
}

UStaticMeshComponent* APhotoPuzzlePlatform::StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform)
{
	auto* Replacement = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
	if (!Replacement)
		return nullptr;

	Replacement->SetVisibility(false);
	Replacement->SetMobility(EComponentMobility::Static);
	Replacement->SetTransform(RelativeTransform);
	Result.UseRuntimeTriangleMeshCollision();
	if (!Replacement->PrepareStaticMeshCollision(Result, FName("BlockAll")))
	{
		DestroyComponent(Replacement);
		return nullptr;
	}
	return Replacement;
}

void APhotoPuzzlePlatform::CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
	const FFrustumPlanes* CutPlanes)
{
	UStaticMeshComponent* Source = PhotoResultComponent ? PhotoResultComponent : Mesh;
	if (CutPlanes)
	{
		PhotoCutState = std::make_unique<FPhotoCutState>();
		PhotoCutState->PreviousComponent = PhotoResultComponent;
		PhotoCutState->PreviousMesh = std::move(PhotoResultMesh);
		PhotoCutState->SourceCollision.CopyBodyInstancePropertiesFrom(Source->GetBodyInstance());
		PhotoCutState->BoxCollision.CopyBodyInstancePropertiesFrom(Box->GetBodyInstance());
		PhotoCutState->bSourceUsedDefaultCollision = Source->UsesDefaultCollision();
		PhotoCutState->bBoxUsedDefaultCollision = Box->UsesDefaultCollision();
		PhotoCutState->bSourceVisible = Source->IsVisible();
		PreviousCutPlanes = *CutPlanes;
	}
	PhotoResultMesh = std::move(Result);
	PhotoResultComponent = Replacement;
	bPhotoCut = CutPlanes != nullptr;

	Source->SetVisibility(false);
	Source->SetCollisionProfileName(FName("NoCollision"));
	Box->SetCollisionProfileName(FName("NoCollision"));
	if (Replacement)
	{
		Replacement->SetVisibility(true);
		if (CutPlanes)
			Replacement->RegisterComponent();
	}
}

void APhotoPuzzlePlatform::UndoPhotoCut()
{
	if (!PhotoCutState)
		return;

	if (PhotoResultComponent)
		DestroyComponent(PhotoResultComponent);
	PhotoResultComponent = PhotoCutState->PreviousComponent;
	PhotoResultMesh = std::move(PhotoCutState->PreviousMesh);

	UStaticMeshComponent* Source = PhotoResultComponent ? PhotoResultComponent : Mesh;
	Source->SetVisibility(PhotoCutState->bSourceVisible);
	Source->GetBodyInstance().CopyBodyInstancePropertiesFrom(PhotoCutState->SourceCollision);
	Source->SetUseDefaultCollision(PhotoCutState->bSourceUsedDefaultCollision);
	Source->RecreatePhysicsState();
	Box->GetBodyInstance().CopyBodyInstancePropertiesFrom(PhotoCutState->BoxCollision);
	Box->SetUseDefaultCollision(PhotoCutState->bBoxUsedDefaultCollision);
	Box->RecreatePhysicsState();
	PhotoCutState.reset();
	bPhotoCut = false;
}

bool APhotoPuzzlePlatform::IsSimulatingPhysics() const
{
	return Box->IsSimulatingPhysics();
}

void APhotoPuzzlePlatform::ApplyPieceBody(const FPhotoPuzzlePiece& Piece)
{
	// 원본 Box의 Mobility와 물리 바디 설정(시뮬레이션·중력·감쇠·질량·물리 머티리얼·충돌 등)을 그대로 이어받는다.
	// 고정된 조각은 잘린 메시 자체의 충돌(삼각형 메시)을 그대로 쓴다.
	// 시뮬레이션하는 조각은 원본 Box로 충돌·물리를 맡긴다. 물리 바디는 루트에만 생기고,
	// 삼각형 메시는 동적으로 시뮬레이션할 수 없기 때문이다. 보이는 메시는 Box를 따라 움직인다
	if (!Piece.BodySettings || Piece.Mobility != EComponentMobility::Movable || !Piece.BodySettings->bSimulatePhysics)
		return;

	if (PhotoResultComponent)
	{
		PhotoResultComponent->SetCollisionProfileName(FName("NoCollision"));
		PhotoResultComponent->SetMobility(EComponentMobility::Movable);
	}
	Box->BoxExtent = Piece.BoxExtent;
	Box->GetBodyInstance().CopyBodyInstancePropertiesFrom(*Piece.BodySettings);
	Box->SetMobility(EComponentMobility::Movable);
	Box->RecreatePhysicsState();
}

void APhotoPuzzlePlatform::BeginPlay()
{
	Super::BeginPlay();
	UStaticMesh* Source = Mesh->GetStaticMesh();
	const FVector Extent = DebugCutHalfExtent;
	if (DebugSourceMesh || !Source || Extent.X <= 0.0f || Extent.Y <= 0.0f || Extent.Z <= 0.0f)
		return;

	// This PIE fixture uses a box centered at the mesh origin in mesh-local units.
	const FPlane Planes[] = {{XAxisVector, Extent.X}, {-XAxisVector, Extent.X},
		{YAxisVector, Extent.Y}, {-YAxisVector, Extent.Y}, {ZAxisVector, Extent.Z}, {-ZAxisVector, Extent.Z}};
	FStaticMeshData Result;
	int32 CutSlot = INDEX_NONE;
	const auto Status = SubtractVolumeFromClosedConvexMesh(Source->GetMeshData(), Planes, CaptureClipTolerance,
		Result, CutSlot);
	DebugSourceBoxSettings.CopyBodyInstancePropertiesFrom(Box->GetBodyInstance());
	bDebugBoxUsedDefaultCollision = Box->UsesDefaultCollision();
	DebugSourceMeshMobility = Mesh->GetMobility();
	if (Status == EMeshSubtractResult::Removed)
	{
		DebugSourceMesh = Source;
		Mesh->SetStaticMesh(nullptr);
		Box->SetCollisionProfileName(FName("NoCollision"));
		return;
	}
	if (Status != EMeshSubtractResult::Subtracted)
	{
		if (Status != EMeshSubtractResult::Unchanged)
			KRS_LOG(Warning, "[PhotoPuzzle] Debug volume subtraction failed ({})", static_cast<int32>(Status));
		return;
	}

	auto VertexBuffer = RenderCommand::CreateStaticVertexBuffer(Result.Vertices.GetData(),
		sizeof(FVertex) * static_cast<uint32>(Result.Vertices.Num()), sizeof(FVertex));
	auto IndexBuffer = RenderCommand::CreateStaticIndexBuffer(Result.Indices.GetData(), Result.Indices.Num());
	if (!VertexBuffer || !IndexBuffer)
	{
		KRS_LOG(Warning, "[PhotoPuzzle] Could not upload the debug volume subtraction mesh");
		return;
	}
	DebugResultMesh.reset(NewObject<UStaticMesh>(Mesh));
	UStaticMesh* CutMesh = DebugResultMesh.get();
	CutMesh->MeshData = std::move(Result);
	CutMesh->VertexBuffer = std::move(VertexBuffer);
	CutMesh->IndexBuffer = std::move(IndexBuffer);
	CutMesh->Materials = Source->Materials;
	CutMesh->Materials.SetNum(CutMesh->MeshData.MaterialSlots.Num());
	if (bDebugShowCavity)
	{
		DebugShellMaterial.reset(MakePhotoMaterial(FVector4(0.2f, 0.65f, 0.9f, 0.23f), EMaterialBlendMode::Translucent));
		for (int32 Slot = 0; Slot < CutMesh->Materials.Num(); ++Slot)
			CutMesh->Materials[Slot] = DebugShellMaterial.get();
	}
	if (CutSlot != INDEX_NONE)
	{
		DebugCutMaterial.reset(MakePhotoMaterial(FVector4(1.0f, 0.43f, 0.08f, 1.0f), EMaterialBlendMode::Opaque));
		CutMesh->Materials[CutSlot] = DebugCutMaterial.get();
	}
	CutMesh->RebuildRenderData();
	CutMesh->UseRuntimeTriangleMeshCollision();

	Mesh->SetMobility(EComponentMobility::Static);
	if (!Mesh->TrySetStaticMeshWithCollision(CutMesh, FName("BlockAll")))
	{
		Mesh->SetMobility(DebugSourceMeshMobility);
		DebugResultMesh.reset();
		DebugCutMaterial.reset();
		DebugShellMaterial.reset();
		KRS_LOG(Warning, "[PhotoPuzzle] Could not register the debug volume subtraction collision");
		return;
	}
	DebugSourceMesh = Source;
	// Keep the original box live until the replacement body is registered.
	Box->SetCollisionProfileName(FName("NoCollision"));
}

void APhotoPuzzlePlatform::EndPlay()
{
	if (PhotoResultComponent)
	{
		DestroyComponent(PhotoResultComponent);
		PhotoResultComponent = nullptr;
		PhotoResultMesh.reset();
	}
	if (PhotoCutState)
	{
		if (PhotoCutState->PreviousComponent)
			DestroyComponent(PhotoCutState->PreviousComponent);
		PhotoCutState.reset();
	}
	if (DebugSourceMesh)
	{
		Mesh->SetCollisionProfileName(FName("NoCollision"));
		Mesh->SetStaticMesh(DebugSourceMesh);
		Mesh->SetMobility(DebugSourceMeshMobility);
		Box->GetBodyInstance().CopyBodyInstancePropertiesFrom(DebugSourceBoxSettings);
		Box->SetUseDefaultCollision(bDebugBoxUsedDefaultCollision);
		DebugSourceMesh = nullptr;
		DebugResultMesh.reset();
		DebugCutMaterial.reset();
		DebugShellMaterial.reset();
	}
	Super::EndPlay();
}

APhotoPuzzleBackdrop::APhotoPuzzleBackdrop()
{
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>("BackdropMesh");
	SetRootComponent(Mesh);
	Mesh->SetCollisionProfileName(FName("NoCollision"));
	Mesh->bCastShadow = false;

	auto* Protection = CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
	Protection->bShowProtectedLook = false;
}

APhotoPuzzleBackdrop::~APhotoPuzzleBackdrop() = default;

void APhotoPuzzleBackdrop::EndPlay()
{
	if (Mesh)
		Mesh->SetStaticMesh(nullptr);
	BackdropMesh.reset();
	BackdropTexture.reset();
	BackdropMaterial = nullptr;
	Super::EndPlay();
}

bool APhotoPuzzleBackdrop::InitializeBackdrop(const FStaticMeshData& MeshData, TSharedPtr<UTexture2D> InTexture)
{
	if (!Mesh || !InTexture || MeshData.Vertices.IsEmpty() || MeshData.Indices.IsEmpty())
		return false;

	BackdropMaterial = MakePhotoMaterial(FVector4(1.0f, 1.0f, 1.0f, 1.0f), EMaterialBlendMode::Opaque);
	if (!BackdropMaterial)
		return false;
	BackdropMaterial->SetBaseColorTexture(InTexture.get());
	BackdropMaterial->SamplerState = ESamplerState::LinearClamp;
	BackdropMaterial->bTwoSided = false;
	BackdropMaterial->bInverseToneMap = true;
	BackdropMaterial->SyncLegacyStates();

	TArray<UMaterial*> Materials;
	Materials.Add(BackdropMaterial);
	BackdropMesh = MakePhotoMesh(this, MeshData, Materials, INDEX_NONE);
	if (!BackdropMesh)
		return false;

	BackdropTexture = std::move(InTexture);
	Mesh->SetStaticMesh(BackdropMesh.get());
	Mesh->SetMaterial(0, BackdropMaterial);
	return true;
}

APhotoPuzzleExit::APhotoPuzzleExit()
{
	auto* Box = CreateDefaultSubobject<UBoxComponent>("ExitBox");
	SetRootComponent(Box);
	Box->BoxExtent = FVector(65.0f, 120.0f, 120.0f);
	Box->SetCollisionProfileName(FName("Trigger"));
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);

	// 텔레포터 FBX 메시 3종 (본체, 발판 매트, 옆 박스). 정면은 +X, 바닥은 로컬 Z = -120
	TeleporterMesh = CreateDefaultSubobject<UStaticMeshComponent>("TeleporterMesh");
	TeleporterMesh->SetupAttachment(Box);
	TeleporterMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -120.0f));
	TeleporterMesh->SetCollisionProfileName(FName("NoCollision"));

	TeleporterMatMesh = CreateDefaultSubobject<UStaticMeshComponent>("TeleporterMatMesh");
	TeleporterMatMesh->SetupAttachment(Box);
	TeleporterMatMesh->SetRelativeLocation(FVector(108.0f, 0.0f, -120.0f));
	TeleporterMatMesh->SetCollisionProfileName(FName("NoCollision"));

	TeleporterBoxMesh = CreateDefaultSubobject<UStaticMeshComponent>("TeleporterBoxMesh");
	TeleporterBoxMesh->SetupAttachment(Box);
	TeleporterBoxMesh->SetRelativeLocation(FVector(-12.0f, 92.0f, -120.0f));
	TeleporterBoxMesh->SetCollisionProfileName(FName("NoCollision"));

	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");
	UMaterial* MarkerMaterial = nullptr;
	if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
	{
		MarkerMaterial = UMaterial::CreateInstance(Base);
		MarkerMaterial->BaseColor = FVector4(0.1f, 0.85f, 0.65f, 1.0f);
		MarkerMaterial->ShadingModel = EMaterialShadingModel::Unlit;
	}
	const auto AddMarker = [&](const char* Name, const FVector& Location, const FVector& Scale) -> UStaticMeshComponent*
	{
		auto* Mesh = CreateDefaultSubobject<UStaticMeshComponent>(Name);
		Mesh->SetupAttachment(Box);
		Mesh->SetRelativeLocation(Location);
		Mesh->SetRelativeScale3D(Scale);
		Mesh->SetStaticMesh(Cube);
		Mesh->SetMaterial(0, MarkerMaterial);
		Mesh->SetCollisionProfileName(FName("NoCollision"));
		return Mesh;
	};
	LeftPost = AddMarker("LeftPost", FVector(0, -130, 5), FVector(0.3f, 0.2f, 2.5f));
	RightPost = AddMarker("RightPost", FVector(0, 130, 5), FVector(0.3f, 0.2f, 2.5f));
	Lintel = AddMarker("Lintel", FVector(0, 0, 140), FVector(0.3f, 2.8f, 0.2f));

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = "";
	Interactable->ActionLabel = "Teleport";
	Interactable->MaxInteractDistance = 320.0f;

	// 텔레포터(출구)는 찍히지도, 사진으로 덮여 지워지지도 않는다 (#5). 이미 눈에 띄는 색이라 보호 색은 입히지 않는다
	auto* Protection = CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
	Protection->bShowProtectedLook = false;

	ApplyTeleporterVisuals();
}

void APhotoPuzzleExit::PostConstruct()
{
	Super::PostConstruct();
	ApplyTeleporterVisuals();
}

void APhotoPuzzleExit::ApplyTeleporterVisuals()
{
	UStaticMesh* Body = bUseTeleporterMesh
		? UAssetManager::GetAssetByPath<UStaticMesh>("Engine/Models/Teleporter/Teleporter_Static.fbx.bin")
		: nullptr;
	const bool bShowFbx = Body != nullptr;

	if (TeleporterMesh)
	{
		TeleporterMesh->SetStaticMesh(Body);
		TeleporterMesh->SetVisibility(bShowFbx);
		if (bShowFbx && TeleporterMesh->GetNumMaterials() > 5)
		{
			if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
			{
				UMaterial* ScreenMat = UMaterial::CreateInstance(Base);
				ScreenMat->BaseColor = FVector4(0.45f, 0.86f, 0.96f, 1.0f);
				ScreenMat->ShadingModel = EMaterialShadingModel::Unlit;
				ScreenMat->SyncLegacyStates();
				TeleporterMesh->SetMaterial(5, ScreenMat);
			}
		}
	}
	if (TeleporterMatMesh)
	{
		UStaticMesh* Mat = bShowFbx
			? UAssetManager::GetAssetByPath<UStaticMesh>("Engine/Models/Teleporter/Teleporter_Mat_Static.fbx.bin")
			: nullptr;
		TeleporterMatMesh->SetStaticMesh(Mat);
		TeleporterMatMesh->SetVisibility(Mat != nullptr);
	}
	if (TeleporterBoxMesh)
	{
		UStaticMesh* SideBox = bShowFbx
			? UAssetManager::GetAssetByPath<UStaticMesh>("Engine/Models/Teleporter/Teleporter_Box_Static.fbx.bin")
			: nullptr;
		TeleporterBoxMesh->SetStaticMesh(SideBox);
		TeleporterBoxMesh->SetVisibility(SideBox != nullptr);
	}

	for (UStaticMeshComponent* Fallback : {LeftPost, RightPost, Lintel})
		if (Fallback)
			Fallback->SetVisibility(!bShowFbx);
}

void APhotoPuzzleExit::BeginPlay()
{
	Super::BeginPlay();
	bReached = false;
	ApplyTeleporterVisuals();
	if (Interactable)
		Interactable->bInteractable = true;
	Cast<UBoxComponent>(GetRootComponent())->OnComponentBeginOverlap.AddDynamic(this, &APhotoPuzzleExit::HandleBeginOverlap);
}

void APhotoPuzzleExit::EndPlay()
{
	Cast<UBoxComponent>(GetRootComponent())->OnComponentBeginOverlap.RemoveAll(this);
	Super::EndPlay();
}

void APhotoPuzzleExit::HandleBeginOverlap(UPrimitiveComponent*, AActor* OtherActor, UPrimitiveComponent* OtherComponent)
{
	if (bRequireInteractToExit)
		return;
	UWorld* World = GetWorld();
	APawn* Player = World ? World->GetPlayerPawn() : nullptr;
	if (!Player || OtherActor != Player || OtherComponent != Player->GetRootComponent())
		return;
	TriggerExit();
}

void APhotoPuzzleExit::TriggerExit()
{
	UWorld* World = GetWorld();
	if (bReached || !World)
		return;
	bReached = true;
	if (Interactable)
	{
		Interactable->SetHighlighted(false);
		Interactable->bInteractable = false;
	}
	if (auto* PC = Cast<APhotoPuzzlePlayerController>(World->GetPlayerController()))
		PC->SetRewindEnabled(false);
	KRS_LOG(Info, "[PhotoPuzzle] Exit reached");

	auto* Notice = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(Notice);
	auto* Message = NewObject<UTextBlock>(Canvas);
	Message->SetText(ClearMessage.empty() ? "Exit reached" : ClearMessage);
	Message->Anchors = FVector4(0.5f, 0.0f, 0.5f, 0.0f);
	Message->Offsets = FVector4(0.0f, 60.0f, 0.0f, 0.0f);
	Message->AlignmentX = 0.5f;
	Notice->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Canvas->AddChild(Message);
	Notice->SetRootWidget(Canvas);
	Notice->SetOwningWorld(World);
	Notice->AddToViewport();
	if (!Notice->IsInViewport())
		Notice->Destroy();
}
