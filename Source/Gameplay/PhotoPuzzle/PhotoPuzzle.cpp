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
#include "Core/SlicingStats.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "GameFramework/Actor/PortalActor.h"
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
#include "Text/Font.h"
#include "UI/TextBlock.h"
#include "UI/UserWidget.h"

#include <cmath>
#include <cstdio>
#include <format>

namespace
{
constexpr float CaptureClipTolerance = 0.001f;
constexpr float RewindSampleInterval = 0.05f;
constexpr double RewindVisualFadeSeconds = 0.24;
constexpr float RewindVisualStrength = 0.68f;
constexpr float QuickRewindVisualStrength = 0.94f;
constexpr float RewindBandBaseSpeed = 0.35f;
constexpr float QuickRewindBandSpeedMultiplier = 1.75f;
constexpr int32 MaxRewindSamples = 2400;
constexpr double RewindDoubleTapSeconds = 0.25;
constexpr double RewindHoldThresholdSeconds = 0.12;
constexpr float MinQuickRewindSeconds = 0.2f;
constexpr float MaxQuickRewindSeconds = 0.8f;
constexpr float QuickRewindReferenceSpeed = 12.0f;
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
FTransform GetPhotoAnchor(const FVector& Eye, const FRotator& ViewRotation, float AngleSnap, float RollOffsetDeg = 0.0f)
{
	// 2D 화면(Y-down)의 시계 방향(+) 회전과 맞추기 위해 3D Roll은 반대 부호로 적용한다
	const FQuat RollQuat = std::abs(RollOffsetDeg) > KINDA_SMALL_NUMBER
		? FRotator(0.0f, 0.0f, -RollOffsetDeg).Quaternion()
		: FQuat::Identity();

	// 카메라 시점(위치, pitch, yaw, roll) 그대로 따라간다.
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

// Moved shared plane/frustum/backdrop helpers to PhotoAsset.h/.cpp
TSharedPtr<UTexture2D> MakeNonOwningTexturePtr(UTexture2D* Texture)
{
	return Texture ? TSharedPtr<UTexture2D>(Texture, [](UTexture2D*) {}) : TSharedPtr<UTexture2D>{};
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
	UMaterial* FallbackMat = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	for (int32 Slot = 0; Slot < Mesh->Materials.Num(); ++Slot)
	{
		if (!Mesh->Materials[Slot])
			Mesh->Materials[Slot] = FallbackMat;
	}
	if (CutSlot != INDEX_NONE && !Mesh->Materials.IsEmpty())
		Mesh->Materials[CutSlot] = Mesh->Materials[0];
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

bool CanCutPortal(const APortalActor& Portal, const FLuaScriptInstance& Policy, bool bCapture)
{
	return Portal.bPhotoCutTarget &&
		(bCapture ? PhotoProtection::CanCapture(&Portal) : PhotoProtection::CanOverwrite(&Portal)) &&
		Policy.QueryBool("CanCut", Portal.GetName(), true) &&
		(!bCapture || Policy.QueryBool("CanCapture", Portal.GetName(), true, false));
}

EMeshSubtractResult CutPortalSurface(const UStaticMeshComponent& Source, const FFrustumPlanes& Volume, FStaticMeshData& Result)
{
	if (!Source.GetStaticMesh() || !Source.IsShown(true) || !VolumeMayIntersectBounds(Volume, Source))
		return EMeshSubtractResult::Unchanged;

	const FMatrix MeshToWorld = Source.GetWorldMatrix();
	const float Determinant = MeshToWorld.Determinant();
	if (Determinant == 0.0f || !std::isfinite(Determinant))
		return EMeshSubtractResult::Failed;

	const FFrustumPlanes Local = PhotoAsset::ToLocalVolume(Volume, MeshToWorld);
	return SubtractVolumeFromMeshSurface(Source.GetStaticMesh()->GetMeshData(),
		Local.Planes, CaptureClipTolerance, Result);
}

FString GetStaticMeshLabel(const UStaticMesh* Mesh)
{
	if (!Mesh)
		return "None";
	if (!Mesh->GetPath().empty())
		return Mesh->GetPath();
	if (!Mesh->SourceObjPath.empty())
		return Mesh->SourceObjPath;
	return Mesh->GetName();
}

FString GetPlatformAssetLabel(const APhotoPuzzlePlatform& Platform)
{
	return std::format("{} ({})", Platform.GetName(), GetStaticMeshLabel(Platform.GetMesh().GetStaticMesh()));
}

FString GetSolidInitFailureReason(const FMeshCutSolidInitResult& Init)
{
	if (!Init.ErrorMessage.empty())
		return Init.ErrorMessage;
	switch (Init.Error)
	{
	case EMeshCutSolidInitError::InvalidMeshData:
		return "Invalid mesh data";
	case EMeshCutSolidInitError::NonFiniteVertex:
		return "Mesh contains non-finite vertices";
	case EMeshCutSolidInitError::DegenerateTriangle:
		return "Mesh contains degenerate triangles";
	case EMeshCutSolidInitError::OpenOrNonManifold:
		return "Mesh is open or non-manifold";
	case EMeshCutSolidInitError::NonPositiveVolume:
		return "Mesh has non-positive volume";
	case EMeshCutSolidInitError::DecompositionFailed:
		return "Convex cell decomposition failed";
	default:
		return "Unsupported geometry";
	}
}

const FMeshCutSolid* ResolveCurrentCutSolid(const UStaticMesh& Source, const FMeshCutSolid* ExistingSolid,
	EMeshSubtractResult* OutErrorStatus = nullptr, FString* OutFailureReason = nullptr,
	ESlicingTargetMode* OutMode = nullptr, double* OutDecomposeMs = nullptr)
{
	if (OutDecomposeMs)
		*OutDecomposeMs = 0.0;
	if (ExistingSolid)
	{
		if (OutMode)
			*OutMode = ESlicingTargetMode::RemnantRecut;
		return ExistingSolid;
	}
	const bool bHadCache = Source.HasInitialCutSolidCache();
	const uint64 StartCycles = FPlatformTime::GetCycles64();
	const FMeshCutSolidInitResult& Init = Source.GetOrCreateInitialCutSolid();
	const double ElapsedMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - StartCycles);
	if (OutMode)
		*OutMode = bHadCache ? ESlicingTargetMode::InitialCacheReuse : ESlicingTargetMode::FirstDecompose;
	if (OutDecomposeMs)
		*OutDecomposeMs = bHadCache ? 0.0 : ElapsedMs;
	if (!Init.IsValid())
	{
		if (OutErrorStatus)
			*OutErrorStatus = GetMeshCutSolidInitSubtractResult(Init.Error);
		if (OutFailureReason)
			*OutFailureReason = GetSolidInitFailureReason(Init);
		return nullptr;
	}
	return Init.Solid.get();
}

struct FPreparedPhotoChange
{
	APhotoPuzzlePlatform* Target = nullptr;
	APortalActor* Portal = nullptr;
	TUniquePtr<AActor> NewActor;
	TUniquePtr<UStaticMesh> Mesh;
	UStaticMeshComponent* Replacement = nullptr;
	FTransform RelativeTransform;
	std::shared_ptr<const FMeshCutSolid> Solid;
	std::shared_ptr<const FBodyInstance> PhysicsSettings;
	bool bUseBoxPhysics = false;
	int32 StatTargetIndex = INDEX_NONE;
};

class FPhotoWorldChanges
{
public:
	FString FailedAsset;
	FString FailureReason;

	~FPhotoWorldChanges()
	{
		for (FPreparedPhotoChange& Change : Changes)
			if (Change.Replacement)
			{
				Change.Replacement->GetOwner()->DestroyComponent(Change.Replacement);
				Change.Replacement = nullptr;
			}
	}

	bool SetFailure(const FString& Asset, const FString& Reason)
	{
		FailedAsset = Asset;
		FailureReason = Reason;
		return false;
	}

	bool PrepareCut(APhotoPuzzlePlatform& Target, const FFrustumPlanes& WorldVolume,
		FSlicingEventRecord* StatsEvent = nullptr)
	{
		const UStaticMeshComponent& Source = Target.GetMesh();
		const UStaticMesh* StaticMesh = Source.GetStaticMesh();
		if (!StaticMesh)
			return true;

		EMeshSubtractResult InitStatus = EMeshSubtractResult::UnsupportedMesh;
		FString InitReason;
		ESlicingTargetMode Mode = ESlicingTargetMode::InitialCacheReuse;
		double DecomposeMs = 0.0;
		const FMeshCutSolid* CurrentSolid = ResolveCurrentCutSolid(*StaticMesh, Target.GetPhotoCutSolid(),
			&InitStatus, &InitReason, &Mode, &DecomposeMs);
		if (!CurrentSolid)
			return SetFailure(GetPlatformAssetLabel(Target), InitReason);

		const FFrustumPlanes Local = PhotoAsset::ToLocalVolume(WorldVolume, Source.GetWorldMatrix());
		FStaticMeshData Result;
		int32 CutSlot = INDEX_NONE;
		std::shared_ptr<const FMeshCutSolid> Solid;
		FMeshCutTiming CutTiming;
		const auto Status = SubtractVolumeFromMeshCutSolid(*CurrentSolid, Local.Planes, CaptureClipTolerance, Solid,
			Result, CutSlot, nullptr, &CutTiming);
		if (Status == EMeshSubtractResult::Unchanged)
			return true;
		if (Status != EMeshSubtractResult::Subtracted && Status != EMeshSubtractResult::Removed)
		{
			return SetFailure(GetPlatformAssetLabel(Target),
				Status == EMeshSubtractResult::UnsupportedMesh ? "Unsupported mesh geometry" : "Volume subtraction failed");
		}

		int32 StatIndex = INDEX_NONE;
		if (StatsEvent)
		{
			StatIndex = StatsEvent->Targets.Num();
			FSlicingTargetRecord& Record = StatsEvent->Targets.Emplace_GetRef();
			Record.TargetName = GetPlatformAssetLabel(Target);
			Record.Mode = Mode;
			Record.InputTriangles = StaticMesh->GetMeshData().Indices.Num() / 3;
			Record.CellsBefore = GetMeshCutSolidCellCount(*CurrentSolid);
			Record.CellsAfter = (Status == EMeshSubtractResult::Removed || !Solid) ? 0 : GetMeshCutSolidCellCount(*Solid);
			Record.DecomposeMs = DecomposeMs;
			Record.CellCutMs = CutTiming.CellCutMs;
			Record.BoundaryBuildMs = CutTiming.BoundaryBuildMs;
		}

		return PrepareCutResult(Target, std::move(Solid), std::move(Result), CutSlot, StatsEvent, StatIndex);
	}

	bool PrepareCutResult(APhotoPuzzlePlatform& Target, std::shared_ptr<const FMeshCutSolid> Solid,
		FStaticMeshData Result, int32 CutSlot, FSlicingEventRecord* StatsEvent = nullptr,
		int32 StatTargetIndex = INDEX_NONE)
	{
		const UStaticMeshComponent& Source = Target.GetMesh();
		FPreparedPhotoChange& Cut = Changes.Emplace_GetRef();
		Cut.Target = &Target;
		Cut.Solid = std::move(Solid);
		Cut.RelativeTransform = Source.GetTransform();
		Cut.StatTargetIndex = StatTargetIndex;
		if (Result.Indices.IsEmpty())
			return true;

		TArray<UMaterial*> Materials;
		for (int32 Slot = 0; Slot < Source.GetNumMaterials(); ++Slot)
			Materials.Add(Source.GetMaterial(Slot));
		const uint64 PrepStart = FPlatformTime::GetCycles64();
		Cut.Mesh = MakePhotoMesh(&Target, std::move(Result), Materials, CutSlot);
		const double PrepMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - PrepStart);
		if (StatsEvent && StatTargetIndex >= 0 && StatTargetIndex < StatsEvent->Targets.Num())
			StatsEvent->Targets[StatTargetIndex].BufferPrepMs += PrepMs;
		if (Cut.Mesh)
			return true;
		// 메시 없는 항목이 남으면 Apply가 통째로 지운 것(Removed)으로 처리하므로 빼낸다
		Changes.Pop();
		return SetFailure(GetPlatformAssetLabel(Target), "Failed to prepare render buffers");
	}

	bool PreparePortalCut(APortalActor& Portal, FStaticMeshData Result)
	{
		TUniquePtr<UStaticMesh> Mesh;
		if (!Result.Indices.IsEmpty())
		{
			const UStaticMeshComponent& Source = *Portal.GetPhotoCutSource();
			TArray<UMaterial*> Materials;
			for (int32 Slot = 0; Slot < Source.GetNumMaterials(); ++Slot)
				Materials.Add(Source.GetMaterial(Slot));
			Mesh = MakePhotoMesh(&Portal, std::move(Result), Materials, INDEX_NONE);
			if (!Mesh)
				return SetFailure(Portal.GetName(), "Failed to prepare portal render buffers");
		}
		FPreparedPhotoChange& Cut = Changes.Emplace_GetRef();
		Cut.Portal = &Portal;
		Cut.Mesh = std::move(Mesh);
		return true;
	}

	bool PreparePiece(UWorld& World, const FPhotoPuzzlePiece& Piece, const FTransform& Box,
		FSlicingEventRecord* StatsEvent = nullptr)
	{
		FPreparedPhotoChange& Change = Changes.Emplace_GetRef();
		Change.NewActor = World.CreateDeferredActor(APhotoPuzzlePlatform::StaticClass(), NAME_None, &Box);
		Change.Target = Cast<APhotoPuzzlePlatform>(Change.NewActor.get());
		if (!Change.Target)
			return SetFailure("PhotoPiece", "Failed to create deferred piece actor");
		Change.Target->SetPhotoPieceCaptureMetadata(Piece);
		Change.PhysicsSettings = Piece.PhysicsSettings;
		Change.bUseBoxPhysics = Piece.Mobility == EComponentMobility::Movable && Piece.PhysicsSettings;
		if (Change.bUseBoxPhysics && !Piece.CapturedSolid)
			return SetFailure("PhotoPiece", "Movable photo piece is missing FMeshCutSolid");
		Change.Solid = Piece.CapturedSolid;
		Change.RelativeTransform = Piece.MeshInBox;
		const uint64 PrepStart = FPlatformTime::GetCycles64();
		Change.Mesh = MakePhotoMesh(Change.Target, Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot);
		const double PrepMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - PrepStart);
		if (StatsEvent)
			StatsEvent->SpawnedBufferPrepMs += PrepMs;
		if (!Change.Mesh)
			return SetFailure("PhotoPiece", "Failed to prepare piece render buffers");
		return true;
	}

	bool Apply(UWorld& World, TArray<TWeakObjectPtr<APhotoPuzzlePlatform>>& CutTargets,
		TArray<TWeakObjectPtr<AActor>>& Spawned, TArray<TWeakObjectPtr<APortalActor>>& CutPortals,
		FSlicingEventRecord* StatsEvent = nullptr)
	{
		for (FPreparedPhotoChange& Change : Changes)
			if (Change.Mesh)
			{
				const uint64 StageStart = FPlatformTime::GetCycles64();
				Change.Replacement = Change.Portal ? Change.Portal->StagePhotoCut(*Change.Mesh)
					: Change.Target->StagePhotoMesh(*Change.Mesh, Change.RelativeTransform,
						Change.PhysicsSettings.get(), Change.bUseBoxPhysics ? Change.Solid.get() : nullptr);
				const double StageMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - StageStart);
				if (StatsEvent)
				{
					if (Change.StatTargetIndex >= 0 && Change.StatTargetIndex < StatsEvent->Targets.Num())
						StatsEvent->Targets[Change.StatTargetIndex].PhysicsCookRegMs += StageMs;
					else if (Change.NewActor)
						StatsEvent->SpawnedPhysicsCookRegMs += StageMs;
				}
				if (!Change.Replacement)
				{
					const FString Asset = Change.Portal ? Change.Portal->GetName()
						: (Change.Target ? GetPlatformAssetLabel(*Change.Target) : FString("PhotoPiece"));
					return SetFailure(Asset, "Failed to stage mesh or cook physics collision");
				}
			}
		for (FPreparedPhotoChange& Change : Changes)
		{
			if (!Change.Replacement)
				continue;
			const uint64 RegStart = FPlatformTime::GetCycles64();
			FBodyInstance& Body = Change.bUseBoxPhysics
				? Change.Target->GetBox().GetBodyInstance()
				: Change.Replacement->GetBodyInstance();
			const bool bAdded = !Body.IsValidBodyInstance() || Body.AddToScene();
			const double RegMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - RegStart);
			if (StatsEvent)
			{
				if (Change.StatTargetIndex >= 0 && Change.StatTargetIndex < StatsEvent->Targets.Num())
					StatsEvent->Targets[Change.StatTargetIndex].PhysicsCookRegMs += RegMs;
				else if (Change.NewActor)
					StatsEvent->SpawnedPhysicsCookRegMs += RegMs;
			}
			if (!bAdded)
			{
				const FString Asset = Change.Portal ? Change.Portal->GetName()
					: (Change.Target ? GetPlatformAssetLabel(*Change.Target) : FString("PhotoPiece"));
				return SetFailure(Asset, "Failed to register physics body in scene");
			}
		}

		for (FPreparedPhotoChange& Change : Changes)
		{
			if (Change.Portal)
			{
				Change.Portal->CommitPhotoCut(Change.Replacement, std::move(Change.Mesh));
				Change.Replacement = nullptr;
				CutPortals.Add(Change.Portal);
				continue;
			}
			Change.Target->CommitPhotoMesh(Change.Replacement, std::move(Change.Mesh), std::move(Change.Solid),
				!Change.NewActor, Change.bUseBoxPhysics);
			Change.Replacement = nullptr;
			if (Change.NewActor)
			{
				Spawned.Add(Change.Target);
				World.FinishSpawningActor(std::move(Change.NewActor));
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
	const FTransform Anchor = GetPhotoAnchor(SceneView.ViewLocation, SceneView.ViewRotation, 0.0f);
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
				!PhotoProtection::CanCapture(Platform) || Platform->HasDebugPhotoCut())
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

			const FMeshCutSolid* CurrentSolid = ResolveCurrentCutSolid(*Source, Platform->GetPhotoCutSolid());
			if (!CurrentSolid)
				continue;

			const FFrustumPlanes Local = PhotoAsset::ToLocalVolume(Volume, MeshToWorld);
			std::shared_ptr<const FMeshCutSolid> UnusedRemainingSolid;
			FStaticMeshData UnusedRemainingMesh;
			int32 UnusedCutSlot = INDEX_NONE;
			FMeshCutIntersection Intersection;
			const auto Status = SubtractVolumeFromMeshCutSolid(*CurrentSolid, Local.Planes, CaptureClipTolerance,
				UnusedRemainingSolid, UnusedRemainingMesh, UnusedCutSlot, &Intersection);
			if (Status != EMeshSubtractResult::Subtracted && Status != EMeshSubtractResult::Removed)
				continue;

			FPhotoPuzzlePiece Piece;
			Piece.CapturedMesh = std::move(Intersection.Mesh);
			Piece.CapturedSolid = std::move(Intersection.Solid);
			Piece.CutMaterialSlot = Intersection.CutMaterialSlot;
			Piece.CapturedMeshInPhoto = MeshToWorld * WorldToAnchor;
			const FTransform BoxToWorld(PlatformBox.GetWorldRotation(), PlatformBox.GetWorldLocation(), PlatformBox.GetWorldScale3D());
			Piece.BoxInPhoto = BoxToWorld.GetRelativeTransform(Anchor);
			Piece.MeshInBox = Mesh.GetTransform();
			Piece.BoxExtent = PlatformBox.BoxExtent;
			const UPrimitiveComponent& BodyComponent = PlatformBox.GetBodyInstance().IsValidBodyInstance() ||
				!Mesh.GetBodyInstance().IsValidBodyInstance()
				? static_cast<const UPrimitiveComponent&>(PlatformBox) : static_cast<const UPrimitiveComponent&>(Mesh);
			Piece.Mobility = BodyComponent.GetMobility();
			auto Settings = std::make_shared<FBodyInstance>();
			const FBodyInstance& Body = BodyComponent.GetBodyInstance();
			Settings->CopyBodyInstancePropertiesFrom(Body);
			if (Body.IsValidBodyInstance() && Piece.Mobility == EComponentMobility::Movable)
				Settings->bSimulatePhysics = Body.GetBodyType() == EPhysicsBodyType::Simulated;
			Piece.PhysicsSettings = std::move(Settings);
			Piece.bPhotoCaptureTarget = Platform->bPhotoCaptureTarget;
			for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
				Piece.Materials.Add(Mesh.GetMaterial(Slot));
			Data->Pieces.Add(std::move(Piece));
		}

	Data->Texture = NewTexture;
	Data->PhotoVolume = PhotoAsset::ToLocalVolume(Volume, AnchorMatrix);
	Data->PhotoToClip = AnchorMatrix * CroppedViewProjection;
	const FVector LocalForward = WorldToAnchor.TransformVector(SceneView.ViewForward).GetSafeNormal();
	const float BackdropDepth = std::max(FarDepth, SceneView.FarClip * 0.5f);
	Data->BackdropMesh = PhotoAsset::BuildBackdropMeshData(Data->PhotoToClip, LocalForward, BackdropDepth);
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
		std::shared_ptr<const FMeshCutSolid> RemainingSolid;
		FStaticMeshData RemainingMesh;
		int32 CutMaterialSlot = INDEX_NONE;
		int32 StatTargetIndex = INDEX_NONE;
	};

	struct FPortalTarget
	{
		TWeakObjectPtr<APortalActor> Portal;
		TWeakObjectPtr<UStaticMesh> Source;
		FMatrix MeshToWorld;
		FStaticMeshData RemainingMesh;
	};

	TSharedPtr<UTexture2D> Texture;
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<FTarget> Targets;
	TArray<FPortalTarget> PortalTargets;
	TArray<TWeakObjectPtr<AActor>> BlockedActors;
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

UPhotoRewindTimeline::UPhotoRewindTimeline()
{
	Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Font = UAssetManager::GetAssetByPath<UFont>("Engine/Fonts/Pretendard.json");
}

void UPhotoRewindTimeline::Begin(float InOldestTime, float InStartTime, const TArray<FRewindPhotoEvent>& Events,
	EPhotoRewindMode Mode, float InTargetTime, uint64 InTargetSequence)
{
	OldestTime = InOldestTime;
	StartTime = InStartTime;
	CurrentTime = StartTime;
	TargetTime = InTargetTime;
	TargetSequence = InTargetSequence;
	bHasTarget = Mode == EPhotoRewindMode::Quick || Mode == EPhotoRewindMode::FallRecovery;
	FadeStartedAt = -1.0;
	Markers.Reset();

	for (const FRewindPhotoEvent& Event : Events)
	{
		if (Event.BeforeAction && Event.Action != EPhotoRewindAction::None &&
			Event.Time >= OldestTime && Event.Time <= StartTime)
			Markers.Add({Event.Time, Event.Sequence, Event.Action});
	}
}

void UPhotoRewindTimeline::ClearTarget()
{
	bHasTarget = false;
}

void UPhotoRewindTimeline::Finish()
{
	FadeStartedAt = FPlatformTime::Seconds();
}

void UPhotoRewindTimeline::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	constexpr double FadeSeconds = 0.24;
	const float Fade = FadeStartedAt < 0.0 ? 1.0f
		: static_cast<float>(std::clamp(1.0 - (FPlatformTime::Seconds() - FadeStartedAt) / FadeSeconds, 0.0, 1.0));
	const float Opacity = ParentOpacity * RenderOpacity * Fade;
	if (!IsVisible() || Opacity <= 0.0f || CachedRect.W <= 0.0f || CachedRect.H <= 0.0f)
		return;

	const float Scale = CachedScale;
	const float Width = std::min(CachedRect.W * 0.78f, 620.0f * Scale);
	const float Left = CachedRect.X + (CachedRect.W - Width) * 0.5f;
	const float Y = CachedRect.Y + CachedRect.H - 74.0f * Scale;
	const float Span = StartTime - OldestTime;
	const auto GetX = [&](float Time) {
		const float Fraction = Span > 0.0f ? std::clamp((Time - OldestTime) / Span, 0.0f, 1.0f) : 1.0f;
		return Left + Width * Fraction;
	};

	const float HeadX = GetX(CurrentTime);
	const FLinearColor Shadow(0.02f, 0.03f, 0.04f, 0.78f * Opacity);
	const FLinearColor Track(0.88f, 0.9f, 0.94f, 0.55f * Opacity);
	const FLinearColor Cursor(0.96f, 0.98f, 1.0f, Opacity);
	const FLinearColor Target(1.0f, 0.83f, 0.54f, Opacity);
	DrawList.AddLine(FVector2(Left, Y), FVector2(Left + Width, Y), 5.0f * Scale, Shadow);
	DrawList.AddLine(FVector2(Left, Y), FVector2(Left + Width, Y), 2.0f * Scale, Track);

	const auto DrawMarker = [&](float X, float Size, const FLinearColor& Color) {
		const FVector2 LeftTip(X - Size * Scale, Y - (Size + 5.0f) * Scale);
		const FVector2 Tip(X, Y - 5.0f * Scale);
		const FVector2 RightTip(X + Size * Scale, LeftTip.Y);
		DrawList.AddLine(LeftTip, Tip, 4.0f * Scale, Shadow);
		DrawList.AddLine(Tip, RightTip, 4.0f * Scale, Shadow);
		DrawList.AddLine(LeftTip, Tip, 2.0f * Scale, Color);
		DrawList.AddLine(Tip, RightTip, 2.0f * Scale, Color);
	};

	const FMarker* Goal = nullptr;
	float LastMarkerTime = -1.0f;
	for (const FMarker& Marker : Markers)
	{
		if (bHasTarget && Marker.Sequence == TargetSequence)
			Goal = &Marker;
		if (Marker.Time == LastMarkerTime)
			continue;
		DrawMarker(GetX(Marker.Time), 4.0f, Cursor);
		LastMarkerTime = Marker.Time;
	}

	if (bHasTarget)
	{
		const float GoalX = GetX(TargetTime);
		DrawMarker(GoalX, 6.0f, Target);
		if (Font)
		{
			FString Label = "안전 지점";
			if (Goal)
				Label = Goal->Action == EPhotoRewindAction::Capture ? "촬영 직전" : "배치 직전";
			const float FontSize = 17.0f * Scale;
			const float LabelWidth = std::min(FUIDrawList::MeasureText(Label, *Font, FontSize).X, CachedRect.W);
			const float LabelX = std::clamp(GoalX - LabelWidth * 0.5f, CachedRect.X,
				CachedRect.X + CachedRect.W - LabelWidth);
			const FUIRect LabelRect{LabelX, Y - 36.0f * Scale, LabelWidth, 20.0f * Scale};
			DrawList.AddText({LabelRect.X, LabelRect.Y + Scale, LabelRect.W, LabelRect.H},
				Label, *Font, FontSize, Shadow, 1);
			DrawList.AddText(LabelRect, Label, *Font, FontSize, Target, 1);
		}
	}

	const FVector2 HeadTop(HeadX, Y - 3.0f * Scale);
	const FVector2 HeadBottom(HeadX, Y + 7.0f * Scale);
	DrawList.AddLine(HeadTop, HeadBottom, 5.0f * Scale, Shadow);
	DrawList.AddLine(HeadTop, HeadBottom, 2.0f * Scale, Cursor);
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

	PhotoHUD = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(PhotoHUD);
	PhotoFrame = NewObject<UPhotoPuzzleFrame>(Canvas);
	PhotoFrame->Anchors = FVector4(0, 0, 1, 1);
	PhotoFrame->Offsets = FVector4(0, 0, 0, 0);
	PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Canvas->AddChild(PhotoFrame);

	PhotoImage = NewObject<UPhotoPuzzleImage>(Canvas);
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

	RewindTimeline = NewObject<UPhotoRewindTimeline>(Canvas);
	RewindTimeline->Anchors = FVector4(0, 0, 1, 1);
	RewindTimeline->Offsets = FVector4(0, 0, 0, 0);
	RewindTimeline->Visibility = static_cast<int32>(EUIVisibility::Hidden);
	Canvas->AddChild(RewindTimeline);

	PhotoHUD->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	PhotoHUD->SetRootWidget(Canvas);
	PhotoHUD->SetOwningWorld(GetWorld());
	PhotoHUD->OnDestroyed = [this]() {
		PhotoHUD = nullptr;
		PhotoFrame = nullptr;
		PhotoImage = nullptr;
		PhotoPrompt = nullptr;
		RewindTimeline = nullptr;
	};
	PhotoHUD->AddToViewport();
	if (!PhotoHUD->IsInViewport())
		PhotoHUD->Destroy();
}

void APhotoPuzzlePlayerController::EndPlay()
{
	ResetRewindInput();
	ClearInteractionFocus();
	if (IsRewinding())
		StopRewind();
	RewindFadeStrength = 0.0f;
	RewindBandPhase = 0.0f;
	LastRewindVisualTime = -1.0;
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
	DiscardPhotoEvents(RewindEvents.Num());
	CurrentPhotoAssetPath.clear();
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

void APhotoPuzzlePlayerController::ApplyLoadedPhotoAsset(const FPhotoAssetData& Asset, const FString& AssetPath)
{
	++CaptureGeneration;
	bBackdropCapturePending = false;

	PhotoPieces = Asset.Pieces;
	VolumeInPhoto = Asset.VolumeInPhoto;
	PhotoToClip = Asset.PhotoToClip;
	CurrentPhotoAssetPath = PhotoAsset::NormalizeAssetPath(AssetPath);

	UTexture2D* ThumbTex = Asset.ThumbnailPath.empty()
		? nullptr
		: UAssetManager::Get().LoadTexture(Asset.ThumbnailPath, false);
	CapturedTexture = MakeNonOwningTexturePtr(ThumbTex);

	if (Asset.bIncludeBackdrop)
	{
		PhotoBackdropMesh = Asset.BackdropMesh;
		UTexture2D* BgTex = Asset.BackdropTexturePath.empty()
			? nullptr
			: UAssetManager::Get().LoadTexture(Asset.BackdropTexturePath, false);
		BackdropTexture = BgTex ? MakeNonOwningTexturePtr(BgTex) : CapturedTexture;
	}
	else
	{
		PhotoBackdropMesh = FStaticMeshData{};
		BackdropTexture.reset();
	}

	const float AssetAspect = std::clamp(Asset.Aspect, 0.25f, 4.0f);
	const float ThumbW = 300.0f * std::min(1.0f, AssetAspect);
	const float ThumbH = ThumbW / AssetAspect;
	UpdateHeldPhotoVisual(CapturedTexture.get(), AssetAspect);
	if (PhotoImage)
	{
		PhotoImage->TexturePath = Asset.ThumbnailPath;
		PhotoImage->SetTexture(CapturedTexture.get());
		PhotoImage->SetThumbnailSize(FVector2(ThumbW, ThumbH));
		PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
	}

	bHasPhoto = true;
	bPhotoUsed = false;
	bPhotoPreviewDirty = true;
	RebuildPreviews();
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

		if (!Pickup->PhotoAssetPath.empty())
		{
			FPhotoAssetData LoadedAsset;
			FString LoadError;
			if (!PhotoAsset::LoadFromFile(Pickup->PhotoAssetPath, LoadedAsset, &LoadError))
			{
				CaptureStatus = "Failed to load photo";
				KRS_LOG(Warning, "[PhotoPuzzle] Failed to load photo asset '{}': {}",
					Pickup->PhotoAssetPath, LoadError);
				return;
			}

			ClearInteractionFocus();
			PushPhotoEvent({}, {}, Pickup);
			Pickup->SetPickedUp(true);
			ApplyLoadedPhotoAsset(LoadedAsset, Pickup->PhotoAssetPath);
			CaptureStatus = "Picked up " + Pickup->PhotoTitle;
			SetPhotoHeld(true);
			KRS_LOG(Info, "[PhotoPuzzle] Picked up photo: {} ({})", Pickup->PhotoTitle, Pickup->PhotoAssetPath);
			return;
		}

		if (Pickup->bCaptureFromScene)
		{
			if (!Pickup->HasCapturedPhotoData())
				Pickup->CaptureFromWorld();
			const FPreCapturedPhoto* Data = Pickup->GetPreCapturedPhoto();
			if (!Data)
			{
				CaptureStatus = "Failed to capture photo";
				KRS_LOG(Warning, "[PhotoPuzzle] Failed to studio-capture pickup '{}'", Pickup->PhotoTitle);
				return;
			}

			ClearInteractionFocus();
			PushPhotoEvent({}, {}, Pickup);
			Pickup->SetPickedUp(true);
			++CaptureGeneration;
			bBackdropCapturePending = false;
			PhotoPieces = Data->Pieces;
			VolumeInPhoto = Data->PhotoVolume;
			PhotoToClip = Data->PhotoToClip;
			PhotoBackdropMesh = Data->BackdropMesh;
			CapturedTexture = Data->Texture;
			BackdropTexture = Data->Texture;
			CurrentPhotoAssetPath.clear();
			bHasPhoto = true;
			bPhotoUsed = false;
			bPhotoPreviewDirty = true;
			RebuildPreviews();
			UpdateHeldPhotoVisual(CapturedTexture.get(), Data->Aspect);
			if (PhotoImage)
			{
				PhotoImage->TexturePath.clear();
				PhotoImage->SetTexture(CapturedTexture.get());
				const float ThumbW = 300.0f * std::min(1.0f, Data->Aspect);
				const float ThumbH = ThumbW / Data->Aspect;
				PhotoImage->SetThumbnailSize(FVector2(ThumbW, ThumbH));
				PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
			}
			CaptureStatus = "Picked up " + Pickup->PhotoTitle;
			SetPhotoHeld(true);
			KRS_LOG(Info, "[PhotoPuzzle] Picked up photo: {} ({} pieces)", Pickup->PhotoTitle, PhotoPieces.Num());
			return;
		}

		CaptureStatus = "Failed to load photo";
		KRS_LOG(Warning, "[PhotoPuzzle] Pickup '{}' has neither PhotoAssetPath nor bCaptureFromScene enabled",
			Pickup->PhotoTitle);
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

	FSlicingEventRecord StatsEvent;
	StatsEvent.EventId = FSlicingStats::AllocateEventId();
	StatsEvent.Kind = ESlicingEventKind::Capture;
	StatsEvent.EventStartSeconds = FPlatformTime::Seconds();
	StatsEvent.CaptureCallbackFrame = {true, FSlicingStats::GetCurrentFrameId(), 0.0, false, false};
	auto AbortCapture = [&](const FString& Status, const FString& Asset, const FString& Reason)
	{
		CaptureStatus = Status;
		StatsEvent.bSucceeded = false;
		StatsEvent.FailureSummary = std::format("{}: {}", Asset, Reason);
		StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
		KRS_LOG(Warning, "[PhotoPuzzle] Capture aborted - asset '{}' failed: {}", Asset, Reason);
		FSlicingStats::RecordEvent(std::move(StatsEvent));
	};

	UWorld& World = *GetWorld();
	auto Capture = std::make_unique<FPendingCapture>();
	const FTransform Anchor = GetPhotoAnchor(View.ViewLocation, View.ViewRotation, PlacementAngleSnap);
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

			if (auto* Portal = Cast<APortalActor>(Actor))
			{
				const UStaticMeshComponent* Source = Portal->GetPhotoCutSource();
				if (!Source || !CanCutPortal(*Portal, *PhotoPolicy, true))
					continue;
				FStaticMeshData Remaining;
				const auto Status = CutPortalSurface(*Source, Volume, Remaining);
				if (Status == EMeshSubtractResult::Unchanged)
					continue;
				if (Status != EMeshSubtractResult::Subtracted && Status != EMeshSubtractResult::Removed)
				{
					AbortCapture("Capture failed - portal geometry", Portal->GetName(), "Portal surface cut failed");
					return;
				}
				Capture->PortalTargets.Add({Portal, Source->GetStaticMesh(), Source->GetWorldMatrix(), std::move(Remaining)});
				continue;
			}

			auto* Platform = Cast<APhotoPuzzlePlatform>(Actor);
			if (!Platform ||
				!PhotoPolicy->QueryBool("CanCapture", Platform->GetName(), Platform->bPhotoCaptureTarget,
					Platform->IsPlacedPhotoPiece()))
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

			if (Platform->HasDebugPhotoCut())
			{
				if (Platform->IntersectsPhotoVolume(Volume))
				{
					AbortCapture("Capture blocked - target already cut", GetPlatformAssetLabel(*Platform),
						"Target already has debug photo cut");
					return;
				}
				continue;
			}

			EMeshSubtractResult InitStatus = EMeshSubtractResult::UnsupportedMesh;
			FString InitReason;
			ESlicingTargetMode TargetMode = ESlicingTargetMode::InitialCacheReuse;
			double DecomposeMs = 0.0;
			const FMeshCutSolid* CurrentSolid = ResolveCurrentCutSolid(*Source, Platform->GetPhotoCutSolid(),
				&InitStatus, &InitReason, &TargetMode, &DecomposeMs);
			if (!CurrentSolid)
			{
				AbortCapture("Capture failed - unsupported geometry", GetPlatformAssetLabel(*Platform), InitReason);
				return;
			}

			const FFrustumPlanes Local = PhotoAsset::ToLocalVolume(Volume, MeshToWorld);

			FPendingCapture::FTarget Target;
			FMeshCutIntersection Intersection;
			FMeshCutTiming CutTiming;
			const auto Result = SubtractVolumeFromMeshCutSolid(*CurrentSolid, Local.Planes, CaptureClipTolerance,
				Target.RemainingSolid, Target.RemainingMesh, Target.CutMaterialSlot, &Intersection, &CutTiming);
			if (Result == EMeshSubtractResult::Unchanged)
				continue;
			if (Result != EMeshSubtractResult::Subtracted && Result != EMeshSubtractResult::Removed)
			{
				AbortCapture("Capture failed - unsupported geometry", GetPlatformAssetLabel(*Platform),
					Result == EMeshSubtractResult::UnsupportedMesh ? "Unsupported mesh geometry" : "Volume subtraction failed");
				return;
			}

			const int32 StatTargetIndex = StatsEvent.Targets.Num();
			FSlicingTargetRecord& StatTarget = StatsEvent.Targets.Emplace_GetRef();
			StatTarget.TargetName = GetPlatformAssetLabel(*Platform);
			StatTarget.Mode = TargetMode;
			StatTarget.InputTriangles = Source->GetMeshData().Indices.Num() / 3;
			StatTarget.CellsBefore = GetMeshCutSolidCellCount(*CurrentSolid);
			StatTarget.CellsAfter = (Result == EMeshSubtractResult::Removed || !Target.RemainingSolid)
				? 0 : GetMeshCutSolidCellCount(*Target.RemainingSolid);
			StatTarget.IntersectionCells = Intersection.Solid ? GetMeshCutSolidCellCount(*Intersection.Solid) : 0;
			StatTarget.DecomposeMs = DecomposeMs;
			StatTarget.CellCutMs = CutTiming.CellCutMs;
			StatTarget.BoundaryBuildMs = CutTiming.BoundaryBuildMs;

			FPhotoPuzzlePiece Piece;
			Piece.CapturedMesh = std::move(Intersection.Mesh);
			Piece.CapturedSolid = std::move(Intersection.Solid);
			Piece.CutMaterialSlot = Intersection.CutMaterialSlot;

			Piece.CapturedMeshInPhoto = MeshToWorld * WorldToAnchor;
			const FTransform BoxToWorld(Box.GetWorldRotation(), Box.GetWorldLocation(), Box.GetWorldScale3D());
			Piece.BoxInPhoto = BoxToWorld.GetRelativeTransform(Anchor);
			Piece.MeshInBox = Mesh.GetTransform();
			Piece.BoxExtent = Box.BoxExtent;
			const UPrimitiveComponent& BodyComponent = Box.GetBodyInstance().IsValidBodyInstance() ||
				!Mesh.GetBodyInstance().IsValidBodyInstance()
				? static_cast<const UPrimitiveComponent&>(Box) : static_cast<const UPrimitiveComponent&>(Mesh);
			Piece.Mobility = BodyComponent.GetMobility();
			auto Settings = std::make_shared<FBodyInstance>();
			const FBodyInstance& Body = BodyComponent.GetBodyInstance();
			Settings->CopyBodyInstancePropertiesFrom(Body);
			if (Body.IsValidBodyInstance() && Piece.Mobility == EComponentMobility::Movable)
				Settings->bSimulatePhysics = Body.GetBodyType() == EPhysicsBodyType::Simulated;
			Piece.PhysicsSettings = std::move(Settings);
			Piece.bPhotoCaptureTarget = Platform->bPhotoCaptureTarget;
			for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
				Piece.Materials.Add(Mesh.GetMaterial(Slot));
			Capture->Pieces.Add(std::move(Piece));
			Target.Platform = TWeakObjectPtr<APhotoPuzzlePlatform>(Platform);
			Target.Source = TWeakObjectPtr<UStaticMesh>(Source);
			Target.MeshToWorld = MeshToWorld;
			Target.StatTargetIndex = StatTargetIndex;
			Capture->Targets.Add(std::move(Target));
		}

	// The render callback snapshots the intact scene. Apply changes on the next world tick.
	Capture->Texture = std::move(NewTexture);
	Capture->PhotoVolume = PhotoAsset::ToLocalVolume(Volume, AnchorMatrix);
	Capture->PhotoToClip = AnchorMatrix * CroppedViewProjection;
	const FVector LocalForward = WorldToAnchor.TransformVector(View.ViewForward).GetSafeNormal();
	// 배경판은 절삭 볼륨(CaptureMaxDepth)과 분리해 카메라 FarClip의 절반 위치(0.5배)에 배치해 이동 시 Far 클리핑을 방지한다
	const float BackdropDepth = std::max(FarDepth, View.FarClip * 0.5f);
	Capture->BackdropMesh = PhotoAsset::BuildBackdropMeshData(Capture->PhotoToClip, LocalForward, BackdropDepth);
	Capture->Width = Frame.Width;
	Capture->Height = Frame.Height;
	FSlicingStats::SetPendingCaptureEvent(std::move(StatsEvent));
	PendingCapture = std::move(Capture);
	bCapturePending = true;
}

void APhotoPuzzlePlayerController::FinishPhotoCapture()
{
	auto Capture = std::move(PendingCapture);
	bCapturePending = false;
	FSlicingEventRecord StatsEvent;
	if (!FSlicingStats::ConsumePendingCaptureEvent(StatsEvent))
	{
		StatsEvent.EventId = FSlicingStats::AllocateEventId();
		StatsEvent.Kind = ESlicingEventKind::Capture;
		StatsEvent.EventStartSeconds = FPlatformTime::Seconds();
	}
	StatsEvent.ApplyFrame = {true, FSlicingStats::GetCurrentFrameId(), 0.0, false, false};

	auto AbortFinish = [&](const FString& Asset, const FString& Reason)
	{
		CaptureStatus = "Capture failed - original kept";
		StatsEvent.bSucceeded = false;
		StatsEvent.FailureSummary = std::format("{}: {}", Asset, Reason);
		StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
		KRS_LOG(Warning, "[PhotoPuzzle] Capture apply aborted - asset '{}' failed: {}", Asset, Reason);
		FSlicingStats::RecordEvent(std::move(StatsEvent));
	};

	UWorld& World = *GetWorld();
	FPhotoWorldChanges Changes;
	for (FPendingCapture::FTarget& Target : Capture->Targets)
	{
		APhotoPuzzlePlatform* Platform = Target.Platform.Get();
		if (!Platform || !Target.Source.IsValid() || World.IsPendingDestroy(Platform) ||
			!PhotoProtection::CanCapture(Platform) || Platform->GetMesh().GetStaticMesh() != Target.Source.Get() ||
			!(Platform->GetMesh().GetWorldMatrix() == Target.MeshToWorld))
		{
			AbortFinish(Platform ? GetPlatformAssetLabel(*Platform) : FString("MissingTarget"),
				"Target changed or became invalid before apply");
			return;
		}
		if (!Changes.PrepareCutResult(*Platform, std::move(Target.RemainingSolid), std::move(Target.RemainingMesh),
			Target.CutMaterialSlot, &StatsEvent, Target.StatTargetIndex))
		{
			AbortFinish(Changes.FailedAsset, Changes.FailureReason);
			return;
		}
	}
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	for (auto& Target : Capture->PortalTargets)
	{
		APortalActor* Portal = Target.Portal.Get();
		const UStaticMeshComponent* Source = Portal ? Portal->GetPhotoCutSource() : nullptr;
		if (!Source || World.IsPendingDestroy(Portal) || !CanCutPortal(*Portal, *PhotoPolicy, true) ||
			!Target.Source.IsValid() || Source->GetStaticMesh() != Target.Source.Get() || !Source->IsShown(true) ||
			!(Source->GetWorldMatrix() == Target.MeshToWorld))
		{
			AbortFinish(Portal ? Portal->GetName() : FString("MissingPortal"),
				"Portal target changed or became invalid before apply");
			return;
		}
		if (!Changes.PreparePortalCut(*Portal, std::move(Target.RemainingMesh)))
		{
			AbortFinish(Changes.FailedAsset, Changes.FailureReason);
			return;
		}
	}
	TArray<TWeakObjectPtr<APortalActor>> CutPortals;
	auto BeforeAction = CaptureRewindMarker("Capture", Cast<APhotoPuzzleCharacter>(GetPawn()));
	if (!Changes.Apply(World, CutTargets, Spawned, CutPortals, &StatsEvent))
	{
		AbortFinish(Changes.FailedAsset, Changes.FailureReason);
		return;
	}

	StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
	FSlicingStats::RecordEvent(std::move(StatsEvent));
	{
		const FSlicingEventRecord& Logged = FSlicingStats::GetLastEvent();
		KRS_LOG(Info, "[StatSlicing] Capture Event #{} ({} targets): Decomp={:.2f}ms Cut={:.2f}ms Bound={:.2f}ms Buf={:.2f}ms Phys={:.2f}ms Elapsed={:.2f}ms",
			Logged.EventId, Logged.Targets.Num(), Logged.TotalDecomposeMs, Logged.TotalCellCutMs,
			Logged.TotalBoundaryBuildMs, Logged.TotalBufferPrepMs, Logged.TotalPhysicsCookRegMs, Logged.EventElapsedMs);
	}

	const bool bCutPortal = !CutPortals.IsEmpty();
	PushPhotoEvent(std::move(Spawned), std::move(CutTargets), nullptr, nullptr,
		std::move(BeforeAction), EPhotoRewindAction::Capture, std::move(CutPortals));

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
	CurrentPhotoAssetPath.clear();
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
	CaptureStatus = bCutPortal ? "Photo captured - portal disabled" :
		(PhotoPieces.IsEmpty() ? "Photo captured (no geometry)" : "Photo captured");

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
	const FTransform Anchor = GetPhotoAnchor(View.Location, View.Rotation, PlacementAngleSnap, PhotoRollAngle);
	PlacementAnchor = Anchor;
	PlacementVolume = PhotoAsset::ToLocalVolume(VolumeInPhoto, Anchor.GetLocalMatrix().Inverse());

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

bool APhotoPuzzlePlayerController::FindCutTargets(TArray<APhotoPuzzlePlatform*>& OutTargets,
	FString* OutFailedAsset, FString* OutFailureReason) const
{
	return FindCutTargetsForVolume(PlacementVolume, nullptr, OutTargets, OutFailedAsset, OutFailureReason);
}

bool APhotoPuzzlePlayerController::FindCutTargetsForVolume(const FFrustumPlanes& Volume,
	const APerspectivePhotoActor* ExcludedOwner, TArray<APhotoPuzzlePlatform*>& OutTargets,
	FString* OutFailedAsset, FString* OutFailureReason) const
{
	for (ULevel* Level : GetWorld()->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			auto* Platform = Cast<APhotoPuzzlePlatform>(Actor);
			if (!Platform || GetWorld()->IsPendingDestroy(Platform) || !PhotoProtection::CanOverwrite(Platform) ||
				Platform->HasDebugPhotoCut() || Platform->IsSimulatingPhysics() ||
				(ExcludedOwner && ExcludedOwner->IsTargetActor(Platform)))
				continue;
			if (!PhotoPolicy->QueryBool("CanCut", Platform->GetName(), true))
				continue;
			bool bSolidInitFailed = false;
			FString SolidError;
			if (Platform->IntersectsPhotoVolume(Volume, &bSolidInitFailed, &SolidError))
			{
				OutTargets.Add(Platform);
				continue;
			}
			if (bSolidInitFailed)
			{
				if (OutFailedAsset)
					*OutFailedAsset = GetPlatformAssetLabel(*Platform);
				if (OutFailureReason)
					*OutFailureReason = SolidError;
				return false;
			}
		}
	return true;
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

	if (IsPortalTransitionActive() || IsRewinding() || IsPhotoAiming() || bCapturePending)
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
		FString FailedAsset;
		FString FailureReason;
		if (!FindCutTargetsForVolume(CutVolume, &Puzzle, Targets, &FailedAsset, &FailureReason))
		{
			KRS_LOG(Warning, "[PerspectivePhoto] Frustum cut failed for {} (asset '{}': {})",
				Puzzle.GetName(), FailedAsset, FailureReason);
			return;
		}

		FPhotoWorldChanges Changes;
		for (APhotoPuzzlePlatform* Target : Targets)
		{
			if (!Changes.PrepareCut(*Target, CutVolume))
			{
				KRS_LOG(Warning, "[PerspectivePhoto] Could not cut {} (asset '{}': {}) - aborted",
					Puzzle.GetName(), Changes.FailedAsset, Changes.FailureReason);
				return;
			}
		}

		TArray<TWeakObjectPtr<APortalActor>> CutPortals;
		if (Changes.Num() > 0 && !Changes.Apply(World, CutTargets, Spawned, CutPortals))
		{
			KRS_LOG(Warning, "[PerspectivePhoto] Frustum cut failed for {} (asset '{}': {})",
				Puzzle.GetName(), Changes.FailedAsset, Changes.FailureReason);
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
	FSlicingEventRecord StatsEvent;
	StatsEvent.EventId = FSlicingStats::AllocateEventId();
	StatsEvent.Kind = ESlicingEventKind::Placement;
	StatsEvent.EventStartSeconds = FPlatformTime::Seconds();
	StatsEvent.ApplyFrame = {true, FSlicingStats::GetCurrentFrameId(), 0.0, false, false};

	UWorld& World = *GetWorld();
	FPhotoWorldChanges Changes;
	TArray<APhotoPuzzlePlatform*> Targets;
	FString FailedAsset;
	FString FailureReason;
	bool bPrepared = FindCutTargets(Targets, &FailedAsset, &FailureReason);
	for (APhotoPuzzlePlatform* Target : Targets)
	{
		if (!bPrepared)
			break;
		if (!Changes.PrepareCut(*Target, PlacementVolume, &StatsEvent))
		{
			FailedAsset = Changes.FailedAsset;
			FailureReason = Changes.FailureReason;
			bPrepared = false;
			break;
		}
	}

	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	for (ULevel* Level : World.GetLevels())
	{
		if (!bPrepared)
			break;
		for (AActor* Actor : Level->GetActors())
		{
			auto* Portal = Cast<APortalActor>(Actor);
			if (!Portal || World.IsPendingDestroy(Portal) || !CanCutPortal(*Portal, *PhotoPolicy, false))
				continue;
			const UStaticMeshComponent* Source = Portal->GetPhotoCutSource();
			if (!Source)
				continue;
			FStaticMeshData Remaining;
			const auto Status = CutPortalSurface(*Source, PlacementVolume, Remaining);
			if (Status == EMeshSubtractResult::Unchanged)
				continue;
			if ((Status != EMeshSubtractResult::Subtracted && Status != EMeshSubtractResult::Removed) ||
				!Changes.PreparePortalCut(*Portal, std::move(Remaining)))
			{
				FailedAsset = Changes.FailedAsset.empty() ? Portal->GetName() : Changes.FailedAsset;
				FailureReason = Changes.FailureReason.empty() ? FString("Portal surface cut failed") : Changes.FailureReason;
				bPrepared = false;
				break;
			}
		}
	}
	for (int32 Index = 0; bPrepared && Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
		bPrepared = Changes.PreparePiece(World, PhotoPieces[Index], Box, &StatsEvent);
		if (!bPrepared)
		{
			FailedAsset = Changes.FailedAsset;
			FailureReason = Changes.FailureReason;
		}
	}
	TArray<TWeakObjectPtr<APortalActor>> CutPortals;
	auto BeforeAction = bPrepared ? CaptureRewindMarker("Placement", Cast<APhotoPuzzleCharacter>(GetPawn())) : nullptr;
	if (!bPrepared || !Changes.Apply(World, CutTargets, Spawned, CutPortals, &StatsEvent))
	{
		if (FailedAsset.empty())
			FailedAsset = Changes.FailedAsset.empty() ? FString("UnknownAsset") : Changes.FailedAsset;
		if (FailureReason.empty())
			FailureReason = Changes.FailureReason.empty() ? FString("Placement apply failed") : Changes.FailureReason;
		PlacementStatus = "Placement failed - photo kept";
		StatsEvent.bSucceeded = false;
		StatsEvent.FailureSummary = std::format("{}: {}", FailedAsset, FailureReason);
		StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
		FSlicingStats::RecordEvent(std::move(StatsEvent));
		KRS_LOG(Warning, "[PhotoPuzzle] Placement aborted - asset '{}' failed: {} ({})",
			FailedAsset, FailureReason, PlacementStatus);
		return;
	}

	StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
	FSlicingStats::RecordEvent(std::move(StatsEvent));
	{
		const FSlicingEventRecord& Logged = FSlicingStats::GetLastEvent();
		KRS_LOG(Info, "[StatSlicing] Placement Event #{} ({} targets, {} pieces): Decomp={:.2f}ms Cut={:.2f}ms Bound={:.2f}ms Buf={:.2f}ms Phys={:.2f}ms Elapsed={:.2f}ms",
			Logged.EventId, Logged.Targets.Num(), PhotoPieces.Num(), Logged.TotalDecomposeMs, Logged.TotalCellCutMs,
			Logged.TotalBoundaryBuildMs, Logged.TotalBufferPrepMs, Logged.TotalPhysicsCookRegMs, Logged.EventElapsedMs);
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

	PushPhotoEvent(std::move(Spawned), std::move(CutTargets), nullptr, nullptr,
		std::move(BeforeAction), EPhotoRewindAction::Placement, std::move(CutPortals));
	bPhotoUsed = true;
	SetPhotoHeld(false);
	KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces and cut {} targets", PhotoPieces.Num(), Changes.Num() - PhotoPieces.Num());
}

bool APhotoPuzzlePlayerController::StartAutoRewind()
{
	if (!bRewindEnabled || RewindSamples.Num() < 2)
		return false;
	const float MinTime = RewindSamples[0].Time;
	const float Base = bHasGroundedSample ? LastGroundedTime : std::max(MinTime, RecordTime - 1.5f);
	return StartRewind(EPhotoRewindMode::FallRecovery, std::clamp(Base - 0.25f, MinTime, RecordTime));
}

void APhotoPuzzlePlayerController::SetRewindEnabled(bool bInEnabled)
{
	bRewindEnabled = bInEnabled;
	if (!bRewindEnabled)
	{
		ResetRewindInput();
		StopRewind();
	}
}

void APhotoPuzzlePlayerController::PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned,
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets, APhotoPickupActor* PickedUpPhoto,
	APerspectivePhotoActor* MaterializedPerspective, TUniquePtr<FRewindSample> BeforeAction, EPhotoRewindAction Action,
	TArray<TWeakObjectPtr<APortalActor>> CutPortals)
{
	FRewindPhotoEvent& Ev = RewindEvents.Emplace_GetRef();
	Ev.Time = RecordTime;
	Ev.Sequence = NextRewindEventSequence++;
	Ev.Action = Action;
	Ev.BeforeAction = std::move(BeforeAction);
	Ev.Spawned = std::move(Spawned);
	Ev.CutTargets = std::move(CutTargets);
	Ev.CutPortals = std::move(CutPortals);
	Ev.PickedUpPhoto = PickedUpPhoto;
	Ev.MaterializedPerspective = MaterializedPerspective;
	Ev.Pieces = PhotoPieces;
	Ev.Volume = VolumeInPhoto;
	Ev.PhotoToClip = PhotoToClip;
	Ev.BackdropMesh = PhotoBackdropMesh;
	Ev.Texture = CapturedTexture;
	Ev.PhotoAssetPath = CurrentPhotoAssetPath;
	Ev.BackdropTexture = BackdropTexture;
	if (PhotoImage)
		Ev.ImageSize = PhotoImage->GetThumbnailSize();
	Ev.Status = CaptureStatus;
	Ev.bHasPhoto = bHasPhoto;
	Ev.bHeld = IsPhotoHeld();
	Ev.bUsed = bPhotoUsed;
	Ev.bAiming = IsPhotoAiming();
	Ev.AimBlend = AimBlendAlpha;
	Ev.RollAngle = PhotoRollAngle;
}

void APhotoPuzzlePlayerController::ApplyPhotoEvent(const FRewindPhotoEvent& Ev, bool bExact)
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

	for (const auto& PortalPtr : Ev.CutPortals)
		if (APortalActor* Portal = PortalPtr.Get(); Portal && !GetWorld()->IsPendingDestroy(Portal))
			Portal->UndoPhotoCut();

	VolumeInPhoto = Ev.Volume;
	PhotoToClip = Ev.PhotoToClip;
	PhotoBackdropMesh = Ev.BackdropMesh;
	PlacementStatus.clear();
	PhotoPieces = Ev.Pieces;
	CapturedTexture = Ev.Texture;
	CurrentPhotoAssetPath = Ev.PhotoAssetPath;
	BackdropTexture = Ev.BackdropTexture;
	++CaptureGeneration;
	bBackdropCapturePending = false;
	CaptureStatus = Ev.Status;
	bHasPhoto = Ev.bHasPhoto;
	HoldState = EPhotoHoldState::None;
	if (Ev.bHeld && !HeldActor.IsValid())
		HoldState = bExact && Ev.bAiming ? EPhotoHoldState::Aiming : EPhotoHoldState::Ready;
	AimBlendAlpha = bExact ? Ev.AimBlend : 0.0f;
	PhotoRollAngle = bExact ? Ev.RollAngle : 0.0f;
	bPlaceHolding = false;
	PlaceHoldTime = 0.0f;
	bPhotoUsed = Ev.bUsed;
	bPhotoPreviewDirty = true;
	if (IsPhotoHeld() && !HeldActor.IsValid())
		HeldState = EHeldObjectState::Photo;
	else if (HeldState == EHeldObjectState::Photo && !IsPhotoHeld())
		HeldState = HeldActor.IsValid() ? EHeldObjectState::Item : EHeldObjectState::None;

	if (bHasPhoto)
	{
		const float Aspect = Ev.ImageSize.Y > 1.0f ? (Ev.ImageSize.X / Ev.ImageSize.Y) : (300.0f / 188.0f);
		UpdateHeldPhotoVisual(CapturedTexture.get(), Aspect);
		if (PhotoImage)
		{
			PhotoImage->TexturePath.clear();
			PhotoImage->SetTexture(CapturedTexture.get());
			PhotoImage->SetThumbnailSize(Ev.ImageSize);
			PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
		}
	}
	else
	{
		UpdateHeldPhotoVisual(nullptr, 300.0f / 188.0f);
		if (PhotoImage)
		{
			PhotoImage->TexturePath.clear();
			PhotoImage->SetTexture(nullptr);
			PhotoImage->SetMeshOverlay({}, FMatrix());
		}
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

FRewindSample APhotoPuzzlePlayerController::CaptureRewindSample(APhotoPuzzleCharacter& Character, float Time) const
{
	FRewindSample Sample;
	Sample.Time = Time;
	Sample.Location = Character.GetActorLocation();
	Sample.ControlRotation = ControlRotation;
	Sample.bGrounded = Character.CharacterMovementComponent->IsMovingOnGround();
	if (const UCameraComponent* EyeCam = Character.GetEyeCamera())
		Sample.EyeLocation = EyeCam->GetRelativeLocation();
	CaptureInteractables(Sample.Interactables);
	return Sample;
}

TUniquePtr<FRewindSample> APhotoPuzzlePlayerController::CaptureRewindMarker(
	const char* Action, APhotoPuzzleCharacter* Character) const
{
	if (!bRewindEnabled || !Character ||
		(PhotoPolicy && !PhotoPolicy->QueryBool("CanMarkRewindAction", Action, true)))
		return {};

	return MakeUnique<FRewindSample>(CaptureRewindSample(*Character, RecordTime));
}

void APhotoPuzzlePlayerController::RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const bool bGrounded = Character.CharacterMovementComponent->IsMovingOnGround();
	if (RewindSamples.IsEmpty())
	{
		RewindSamples.Add(CaptureRewindSample(Character, RecordTime));
		if (bGrounded) { LastGroundedTime = 0.0f; bHasGroundedSample = true; }
		return;
	}

	RecordTime += DeltaTime;
	SampleAccum += DeltaTime;
	if (bGrounded) { LastGroundedTime = RecordTime; bHasGroundedSample = true; }

	if (SampleAccum < RewindSampleInterval)
		return;
	SampleAccum = std::fmod(SampleAccum, RewindSampleInterval);

	RewindSamples.Add(CaptureRewindSample(Character, RecordTime));

	if (RewindSamples.Num() > MaxRewindSamples)
	{
		RewindSamples.RemoveAt(0, RewindSamples.Num() - MaxRewindSamples);
		int32 Drop = 0;
		while (Drop < RewindEvents.Num() && RewindEvents[Drop].Time < RewindSamples[0].Time)
			++Drop;
		if (Drop > 0)
			DiscardPhotoEvents(Drop);
	}
}

void APhotoPuzzlePlayerController::DiscardPhotoEvents(int32 Count)
{
	if (Count == 0)
		return;

	for (int32 Index = 0; Index < Count; ++Index)
		for (const auto& TargetPtr : RewindEvents[Index].CutTargets)
			if (APhotoPuzzlePlatform* Target = TargetPtr.Get(); Target && !GetWorld()->IsPendingDestroy(Target))
				Target->DiscardOldestPhotoCut();
	for (int32 Index = 0; Index < Count; ++Index)
		for (const auto& PortalPtr : RewindEvents[Index].CutPortals)
			if (APortalActor* Portal = PortalPtr.Get(); Portal && !GetWorld()->IsPendingDestroy(Portal))
				Portal->DiscardOldestPhotoCut();
	RewindEvents.RemoveAt(0, Count);
}

bool APhotoPuzzlePlayerController::StartQuickRewind()
{
	if (IsRewinding() || RewindSamples.IsEmpty())
		return false;

	for (int32 Index = RewindEvents.Num() - 1; Index >= 0; --Index)
	{
		const FRewindPhotoEvent& Event = RewindEvents[Index];
		if (Event.Time < RewindSamples[0].Time)
			break;
		if (!Event.BeforeAction)
			continue;
		if (!StartRewind(EPhotoRewindMode::Quick, Event.Time, Event.Sequence))
			return false;

		QuickRewindStartTime = RewindTime;
		QuickRewindStartedAt = FPlatformTime::Seconds();
		QuickRewindDuration = std::clamp((RewindTime - RewindTargetTime) / QuickRewindReferenceSpeed,
			MinQuickRewindSeconds, MaxQuickRewindSeconds);
		return true;
	}
	return false;
}

bool APhotoPuzzlePlayerController::StartRewind(EPhotoRewindMode Mode, float TargetTime, uint64 TargetSequence)
{
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bRewindEnabled || !Character || RewindSamples.IsEmpty())
		return false;

	if (IsRewinding())
	{
		if (Mode == EPhotoRewindMode::Hold && RewindMode == EPhotoRewindMode::FallRecovery)
		{
			RewindMode = Mode;
			if (RewindTimeline)
				RewindTimeline->ClearTarget();
		}
		return RewindMode == Mode;
	}

	if (RecordTime - RewindSamples[RewindSamples.Num() - 1].Time > 0.001f)
		RewindSamples.Add(CaptureRewindSample(*Character, RecordTime));
	if (RewindSamples.Num() < 2 && Mode != EPhotoRewindMode::Quick)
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
	ClearInteractionFocus();
	SetAllInteractablesRewindSuspended(true);

	ResetRewindInput();
	RewindMode = Mode;
	RewindTime = RecordTime;
	RewindTargetTime = std::clamp(TargetTime, RewindSamples[0].Time, RecordTime);
	RewindHoldTime = 0.0f;
	QuickRewindTargetSequence = TargetSequence;
	if (RewindTimeline)
	{
		RewindTimeline->Begin(RewindSamples[0].Time, RewindTime, RewindEvents,
			Mode, RewindTargetTime, QuickRewindTargetSequence);
		RewindTimeline->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	}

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
	const bool bQuick = RewindMode == EPhotoRewindMode::Quick;
	const bool bHold = RewindMode == EPhotoRewindMode::Hold;
	const float Speed = bHold ? std::min(5.0f, 1.5f + RewindHoldTime * 1.4f) : 2.2f;
	const float MinTime = RewindSamples[0].Time;
	const float StopLimit = bHold ? MinTime : RewindTargetTime;
	bool bReachedTarget = false;
	if (bQuick)
	{
		const double Elapsed = FPlatformTime::Seconds() - QuickRewindStartedAt;
		bReachedTarget = Elapsed >= QuickRewindDuration;
		const float Progress = static_cast<float>(std::clamp(Elapsed / QuickRewindDuration, 0.0, 1.0));
		RewindTime = bReachedTarget ? StopLimit : std::max(StopLimit, QuickRewindStartTime
			+ (StopLimit - QuickRewindStartTime) * Progress);
	}
	else
	{
		RewindTime = std::max(StopLimit, RewindTime - Dt * Speed);
		bReachedTarget = !bHold && RewindTime <= StopLimit;
	}

	TUniquePtr<FRewindSample> ExactSample;
	while (!RewindEvents.IsEmpty())
	{
		const FRewindPhotoEvent& Latest = RewindEvents[RewindEvents.Num() - 1];
		const bool bShouldUndo = bQuick
			? (bReachedTarget ? Latest.Sequence >= QuickRewindTargetSequence : Latest.Time > RewindTime)
			: (RewindTime <= MinTime ? Latest.Time >= RewindTime : Latest.Time > RewindTime);
		if (!bShouldUndo)
			break;

		FRewindPhotoEvent Event = std::move(RewindEvents[RewindEvents.Num() - 1]);
		RewindEvents.Pop();
		const bool bTarget = bQuick && Event.Sequence == QuickRewindTargetSequence;
		if (bTarget)
		{
			ExactSample = std::move(Event.BeforeAction);
			HeldActor.Reset();
		}
		ApplyPhotoEvent(Event, bTarget);
	}

	int32 Hi = RewindSamples.Num() - 1;
	while (Hi > 0 && RewindSamples[Hi - 1].Time >= RewindTime)
		--Hi;
	const int32 Lo = std::max(0, Hi - 1);
	const FRewindSample& A = RewindSamples[Lo];
	const FRewindSample& B = RewindSamples[Hi];
	const float Span = B.Time - A.Time;
	const float Alpha = (Lo != Hi && Span > 1e-5f) ? std::clamp((RewindTime - A.Time) / Span, 0.0f, 1.0f) : 0.0f;

	if (ExactSample)
		ApplyRewindSample(Character, *ExactSample, *ExactSample, 0.0f);
	else
		ApplyRewindSample(Character, A, B, Alpha);

	if (auto* PCM = GetCameraManager())
		PCM->VignetteIntensity += (0.55f - PCM->VignetteIntensity) * std::min(1.0f, Dt * 10.0f);

	if (PhotoHUD)
	{
		PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		char Buf[64];
		if (bHold)
			std::snprintf(Buf, sizeof(Buf), "<< REWIND  %.1fx     Release R to resume", Speed);
		else
			std::snprintf(Buf, sizeof(Buf), "%s", bQuick ? "<< QUICK REWIND" : "<< AUTO REWIND");
		PhotoPrompt->SetText(Buf);
	}

	if (RewindTimeline)
		RewindTimeline->SetTime(RewindTime);
	if (bReachedTarget)
		StopRewind(ExactSample.get());
}

void APhotoPuzzlePlayerController::ApplyRewindSample(
	APhotoPuzzleCharacter& Character, const FRewindSample& A, const FRewindSample& B, float Alpha)
{
	const FVector Loc = A.Location + (B.Location - A.Location) * Alpha;
	ControlRotation = FRotator(
		LerpAngle(A.ControlRotation.Pitch, B.ControlRotation.Pitch, Alpha),
		LerpAngle(A.ControlRotation.Yaw, B.ControlRotation.Yaw, Alpha), 0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(Loc, FRotator(0.0f, ControlRotation.Yaw, 0.0f), false);
	if (UCameraComponent* EyeCam = Character.GetEyeCamera())
		EyeCam->SetRelativeLocation(A.EyeLocation + (B.EyeLocation - A.EyeLocation) * Alpha);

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
}

float APhotoPuzzlePlayerController::GetRewindVisualStrength() const
{
	if (IsRewinding())
		return GetRewindMode() == EPhotoRewindMode::Quick ? QuickRewindVisualStrength : RewindVisualStrength;

	if (RewindFadeStrength <= 0.0f)
		return 0.0f;
	const double Elapsed = FPlatformTime::Seconds() - RewindFadeStartedAt;
	const float Remaining = static_cast<float>(std::clamp(1.0 - Elapsed / RewindVisualFadeSeconds, 0.0, 1.0));
	return RewindFadeStrength * Remaining * Remaining * (3.0f - 2.0f * Remaining);
}

void APhotoPuzzlePlayerController::GetRewindVisualParams(float& OutStrength, float& OutTimeSeconds, float& OutBandPhase)
{
	OutStrength = GetRewindVisualStrength();
	if (OutStrength <= 0.0f)
	{
		OutTimeSeconds = 0.0f;
		OutBandPhase = 0.0f;
		RewindBandPhase = 0.0f;
		LastRewindVisualTime = -1.0;
		return;
	}

	const double Now = FPlatformTime::Seconds();
	const double DeltaSeconds = LastRewindVisualTime >= 0.0 ? std::clamp(Now - LastRewindVisualTime, 0.0, 0.1) : 0.0;
	LastRewindVisualTime = Now;

	const float SpeedMultiplier = (IsRewinding() && GetRewindMode() == EPhotoRewindMode::Quick)
		? QuickRewindBandSpeedMultiplier
		: 1.0f;
	RewindBandPhase = std::fmod(RewindBandPhase + static_cast<float>(DeltaSeconds) * RewindBandBaseSpeed * SpeedMultiplier, 1.0f);

	// Keep the shader clock small enough to retain sub-frame precision.
	OutTimeSeconds = static_cast<float>(std::fmod(Now, 120.0));
	OutBandPhase = RewindBandPhase;
}

void APhotoPuzzlePlayerController::StopRewind(const FRewindSample* ExactSample)
{
	if (!IsRewinding())
		return;

	int32 Keep = RewindSamples.Num();
	while (Keep > 1 && RewindSamples[Keep - 1].Time > RewindTime)
		--Keep;
	RewindSamples.SetNum(Keep);

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	const bool bGrounded = ExactSample ? ExactSample->bGrounded
		: (!RewindSamples.IsEmpty() && RewindSamples[RewindSamples.Num() - 1].bGrounded);
	if (ExactSample)
	{
		if (!RewindSamples.IsEmpty() && RewindSamples[RewindSamples.Num() - 1].Time == RewindTime)
			RewindSamples[RewindSamples.Num() - 1] = *ExactSample;
		else
			RewindSamples.Add(*ExactSample);
	}
	else if (Character && (RewindSamples.IsEmpty() || RewindSamples[RewindSamples.Num() - 1].Time < RewindTime))
	{
		FRewindSample EndSample = CaptureRewindSample(*Character, RewindTime);
		EndSample.bGrounded = bGrounded;
		RewindSamples.Add(std::move(EndSample));
	}

	RecordTime = RewindTime;
	SampleAccum = 0.0f;
	bHasGroundedSample = false;
	for (int32 i = RewindSamples.Num() - 1; i >= 0; --i)
	{
		if (RewindSamples[i].bGrounded) { LastGroundedTime = RewindSamples[i].Time; bHasGroundedSample = true; break; }
	}

	if (RewindTimeline)
		RewindTimeline->Finish();
	RewindFadeStrength = GetRewindVisualStrength();
	RewindFadeStartedAt = FPlatformTime::Seconds();
	RewindMode = EPhotoRewindMode::None;
	QuickRewindTargetSequence = 0;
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

void APhotoPuzzlePlayerController::ResetRewindInput()
{
	RewindPressedAt = -1.0;
	FirstRewindTapAt = -1.0;
}

void APhotoPuzzlePlayerController::ClearInputState()
{
	ResetRewindInput();
	if (RewindMode == EPhotoRewindMode::Quick)
		StopRewind();
	Super::ClearInputState();
}

void APhotoPuzzlePlayerController::UpdateRewindInput()
{
	if (RewindPressedAt < 0.0 || !IsKeyDown(static_cast<int32>(EKeyCode::R)) ||
		FPlatformTime::Seconds() - RewindPressedAt < RewindHoldThresholdSeconds)
		return;

	ResetRewindInput();
	if (!RewindSamples.IsEmpty())
		StartRewind(EPhotoRewindMode::Hold, RewindSamples[0].Time);
}

void APhotoPuzzlePlayerController::ResetFrameInput()
{
	Super::ResetFrameInput();
	if (RewindMode == EPhotoRewindMode::Hold && !IsKeyDown(static_cast<int32>(EKeyCode::R)))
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
	UpdateRewindInput();
	if (PendingCapture)
		FinishPhotoCapture();
	if (PhotoFrame)
		PhotoFrame->UpdateShutter(DeltaTime);
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (IsRewinding() && Character)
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
	if (IsPortalTransitionActive())
		return;
	Super::InputAxis(Axis, Delta);
	if ((Axis == EGameInputAxis::MouseX || Axis == EGameInputAxis::MouseY) && std::abs(Delta) > 0.01f)
		bPerspectiveLookInputThisFrame = true;
	if (Axis == EGameInputAxis::MouseWheel && Delta != 0.0f && IsPhotoAiming() && !IsRewinding() && !GetWorld()->IsPaused())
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
	if (IsPortalTransitionActive())
		return;

	if (Key == static_cast<int32>(EKeyCode::R))
	{
		if (!bRewindEnabled || GetWorld()->IsPaused() || RewindMode == EPhotoRewindMode::Quick)
			return;

		const double Now = FPlatformTime::Seconds();
		if (bPressed && RewindMode != EPhotoRewindMode::Hold)
		{
			RewindPressedAt = Now;
		}
		else if (bReleased)
		{
			if (RewindMode == EPhotoRewindMode::Hold)
				StopRewind();

			const double PressedAt = RewindPressedAt;
			RewindPressedAt = -1.0;
			if (IsRewinding() || PressedAt < 0.0 || Now - PressedAt >= RewindHoldThresholdSeconds)
			{
				FirstRewindTapAt = -1.0;
			}
			else if (FirstRewindTapAt >= 0.0 && PressedAt - FirstRewindTapAt <= RewindDoubleTapSeconds)
			{
				FirstRewindTapAt = -1.0;
				StartQuickRewind();
			}
			else
			{
				FirstRewindTapAt = PressedAt;
			}
		}
		return;
	}

	if (Key == static_cast<int32>(EKeyCode::LButton) && bReleased)
	{
		bPlaceHolding = false;
		PlaceHoldTime = 0.0f;
		return;
	}

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bPressed || !Character || GetWorld()->IsPaused() || IsRewinding())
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
		else
		{
			APortalActor::TryTeleportPlayer(*this);
		}
	}
	else if (Key == static_cast<int32>(EKeyCode::Q) &&
		HeldState != EHeldObjectState::Item && bHasPhoto && !bPhotoUsed && !bCapturePending && !bBackdropCapturePending)
	{
		SetPhotoHeld(!bHeld);
	}
	else if (Key == static_cast<int32>(EKeyCode::G) && bHeld && bHasPhoto && PhotoImage)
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

bool APhotoPuzzlePlatform::IntersectsPhotoVolume(const FFrustumPlanes& WorldVolume,
	bool* OutSolidInitFailed, FString* OutFailureReason) const
{
	if (OutSolidInitFailed)
		*OutSolidInitFailed = false;
	if (PhotoCutSolid && !PhotoResultComponent)
		return false;
	const UStaticMeshComponent& Source = GetMesh();
	const UStaticMesh* StaticMesh = Source.GetStaticMesh();
	if (!StaticMesh || (!Source.IsShown(true) && !Box->IsQueryCollisionEnabled()))
		return false;

	if (!VolumeMayIntersectBounds(WorldVolume, Source))
		return false;

	EMeshSubtractResult InitStatus = EMeshSubtractResult::UnsupportedMesh;
	FString InitReason;
	const FMeshCutSolid* CurrentSolid = ResolveCurrentCutSolid(*StaticMesh, PhotoCutSolid.get(), &InitStatus, &InitReason);
	if (!CurrentSolid)
	{
		if (OutSolidInitFailed)
			*OutSolidInitFailed = true;
		if (OutFailureReason)
			*OutFailureReason = std::move(InitReason);
		return false;
	}
	const FFrustumPlanes Local = PhotoAsset::ToLocalVolume(WorldVolume, Source.GetWorldMatrix());
	return MeshCutSolidIntersectsVolume(*CurrentSolid, Local.Planes, CaptureClipTolerance);
}

UStaticMeshComponent* APhotoPuzzlePlatform::StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform,
	const FBodyInstance* Settings, const FMeshCutSolid* MovableSolid)
{
	auto* Replacement = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
	if (!Replacement)
		return nullptr;

	Replacement->SetVisibility(false);
	Replacement->SetMobility(MovableSolid ? EComponentMobility::Movable : EComponentMobility::Static);
	Replacement->SetTransform(RelativeTransform);
	if (MovableSolid)
	{
		Box->SetMobility(EComponentMobility::Movable);
		auto Hulls = GetMeshCutSolidConvexHulls(*MovableSolid);
		const FMatrix MeshToBox = Replacement->GetWorldMatrix() * Box->GetWorldMatrix().Inverse();
		for (auto& Hull : Hulls)
			for (FVector& Point : Hull)
				Point = MeshToBox.TransformPosition(Point);
		if (!Box->PrepareConvexCollision(std::move(Hulls), *Settings))
		{
			DestroyComponent(Replacement);
			return nullptr;
		}
		Replacement->SetCollisionProfileName(FName("NoCollision"));
		Replacement->SetStaticMesh(&Result);
		return Replacement;
	}
	Result.UseRuntimeTriangleMeshCollision();
	const bool bPrepared = Settings ? Replacement->PrepareStaticMeshCollision(Result, *Settings)
		: Replacement->PrepareStaticMeshCollision(Result, FName("BlockAll"));
	if (!bPrepared)
	{
		DestroyComponent(Replacement);
		return nullptr;
	}
	return Replacement;
}

void APhotoPuzzlePlatform::CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
	std::shared_ptr<const FMeshCutSolid> Solid, bool bCut, bool bUseBoxPhysics)
{
	UStaticMeshComponent* Source = PhotoResultComponent ? PhotoResultComponent : Mesh;
	if (bCut)
	{
		auto Previous = std::make_unique<FPhotoCutState>();
		Previous->PreviousSolid = std::move(PhotoCutSolid);
		Previous->PreviousComponent = PhotoResultComponent;
		Previous->PreviousMesh = std::move(PhotoResultMesh);
		Previous->SourceCollision.CopyBodyInstancePropertiesFrom(Source->GetBodyInstance());
		Previous->BoxCollision.CopyBodyInstancePropertiesFrom(Box->GetBodyInstance());
		Previous->bSourceUsedDefaultCollision = Source->UsesDefaultCollision();
		Previous->bBoxUsedDefaultCollision = Box->UsesDefaultCollision();
		Previous->bSourceVisible = Source->IsVisible();
		PhotoCutHistory.Add(std::move(Previous));
	}
	PhotoResultMesh = std::move(Result);
	PhotoResultComponent = Replacement;
	PhotoCutSolid = std::move(Solid);

	Source->SetVisibility(false);
	Source->SetCollisionProfileName(FName("NoCollision"));
	if (!bUseBoxPhysics)
		Box->SetCollisionProfileName(FName("NoCollision"));
	if (Replacement)
	{
		Replacement->SetVisibility(true);
		if (bCut)
			Replacement->RegisterComponent();
	}
}

void APhotoPuzzlePlatform::UndoPhotoCut()
{
	if (PhotoCutHistory.IsEmpty())
		return;

	auto Previous = std::move(PhotoCutHistory.Last());
	PhotoCutHistory.Pop();
	if (PhotoResultComponent)
		DestroyComponent(PhotoResultComponent);
	PhotoResultComponent = Previous->PreviousComponent;
	PhotoResultMesh = std::move(Previous->PreviousMesh);
	PhotoCutSolid = std::move(Previous->PreviousSolid);

	UStaticMeshComponent* Source = PhotoResultComponent ? PhotoResultComponent : Mesh;
	Source->SetVisibility(Previous->bSourceVisible);
	Source->GetBodyInstance().CopyBodyInstancePropertiesFrom(Previous->SourceCollision);
	Source->SetUseDefaultCollision(Previous->bSourceUsedDefaultCollision);
	Source->RecreatePhysicsState();
	Box->GetBodyInstance().CopyBodyInstancePropertiesFrom(Previous->BoxCollision);
	Box->SetUseDefaultCollision(Previous->bBoxUsedDefaultCollision);
	Box->RecreatePhysicsState();
}

void APhotoPuzzlePlatform::DiscardOldestPhotoCut()
{
	if (PhotoCutHistory.IsEmpty())
		return;

	if (UStaticMeshComponent* Previous = PhotoCutHistory[0]->PreviousComponent)
		DestroyComponent(Previous);
	PhotoCutHistory.RemoveAt(0);
}

bool APhotoPuzzlePlatform::IsSimulatingPhysics() const
{
	return Box->IsSimulatingPhysics();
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
	for (const auto& Previous : PhotoCutHistory)
		if (Previous->PreviousComponent)
			DestroyComponent(Previous->PreviousComponent);
	PhotoCutHistory.Empty();
	PhotoCutSolid.reset();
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
