#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCameraMath.h"

#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor.h"
#include "Render/StaticMeshClipping.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace
{
bool EndsWithKPhotoIgnoreCase(const FString& Path)
{
	constexpr const char* Ext = ".kphoto";
	constexpr size_t ExtLen = 7;
	if (Path.size() < ExtLen)
		return false;
	const size_t Offset = Path.size() - ExtLen;
	for (size_t i = 0; i < ExtLen; ++i)
	{
		if (static_cast<char>(std::tolower(static_cast<unsigned char>(Path[Offset + i]))) != Ext[i])
			return false;
	}
	return true;
}
}

namespace PhotoCaptureCameraMath
{
	float ResolveAspectRatio(int32 PresetIndex, float CustomAspect)
	{
		switch (PresetIndex)
		{
		case 0:
			return Landscape3x2Aspect;
		case 1:
			return Portrait3x4Aspect;
		default:
			return std::isfinite(CustomAspect) ? std::clamp(CustomAspect, 0.25f, 4.0f) : Landscape3x2Aspect;
		}
	}

	void ComputeCaptureResolution(int32 CaptureWidth, float Aspect, uint32& OutWidth, uint32& OutHeight)
	{
		const int32 ClampedW = std::clamp(CaptureWidth, 128, 2048);
		const float SafeAspect = std::isfinite(Aspect) ? std::clamp(Aspect, 0.25f, 4.0f) : Landscape3x2Aspect;
		const int32 ClampedH = std::clamp(static_cast<int32>(std::lround(static_cast<float>(ClampedW) / SafeAspect)), 64, 2048);
		OutWidth = static_cast<uint32>(ClampedW);
		OutHeight = static_cast<uint32>(ClampedH);
	}

	float ComputeCroppedVerticalFovDeg(float PlayerCameraVFovDeg, float FrameHeightFraction)
	{
		return PhotoAsset::ComputeDefaultPhotoVerticalFovDeg(PlayerCameraVFovDeg, FrameHeightFraction);
	}

	FString EnsurePhotoAssetExtension(const FString& RawAssetPath)
	{
		FString Normalized = PhotoAsset::NormalizeAssetPath(RawAssetPath);
		if (Normalized.empty())
			return {};
		if (!EndsWithKPhotoIgnoreCase(Normalized))
			Normalized += ".kphoto";
		return Normalized;
	}

	FMinimalViewInfo BuildCaptureView(
		const FVector& Location,
		const FRotator& Rotation,
		float Aspect,
		float NearClip,
		float FarClip,
		float VerticalFovDeg)
	{
		FMinimalViewInfo POV;
		POV.Location = Location;
		POV.Rotation = Rotation;
		POV.FOV = std::clamp(VerticalFovDeg > 0.0f ? VerticalFovDeg : ComputeCroppedVerticalFovDeg(), 5.0f, 170.0f);
		POV.AspectRatio = std::clamp(Aspect, 0.01f, 16.0f);
		POV.NearClip = std::max(NearClip, 0.5f);
		POV.FarClip = std::max(FarClip, POV.NearClip + 1.0f);
		POV.bIsOrthogonal = false;
		return POV;
	}

	FFrustumPlanes BuildWorldCaptureVolume(const FMinimalViewInfo& POV, float CaptureMaxDepth)
	{
		const FMatrix ViewProj = POV.CalculateViewMatrix() * POV.CalculateProjectionMatrix();
		FFrustumPlanes Volume = ExtractFrustumPlanes(ViewProj);
		const FVector Forward = POV.Rotation.Quaternion().GetForwardVector().GetSafeNormal();
		const float EyeDepth = FVector::Dot(Forward, POV.Location);
		const float SafeNear = std::max(POV.NearClip, 0.5f);
		const float FarDepth = std::clamp(CaptureMaxDepth, SafeNear + 1.0f, POV.FarClip);
		Volume.Planes[4] = {Forward, -EyeDepth - SafeNear};
		Volume.Planes[5] = {-Forward, EyeDepth + FarDepth};
		return Volume;
	}

	void ComputeFrustumCornersWorld(
		const FVector& Location,
		const FRotator& Rotation,
		float Aspect,
		float NearClip,
		float CaptureMaxDepth,
		float VerticalFovDeg,
		FVector OutCorners[8])
	{
		const FQuat Quat = Rotation.Quaternion();
		const FVector Forward = Quat.GetForwardVector().GetSafeNormal();
		const FVector Right = Quat.GetRightVector().GetSafeNormal();
		const FVector Up = Quat.GetUpVector().GetSafeNormal();

		const float SafeNear = std::max(NearClip, 0.5f);
		const float SafeFar = std::max(CaptureMaxDepth, SafeNear + 1.0f);
		const float SafeAspect = std::max(Aspect, 0.01f);
		const float SafeFovDeg = std::clamp(VerticalFovDeg > 0.0f ? VerticalFovDeg : ComputeCroppedVerticalFovDeg(), 5.0f, 170.0f);
		const float HalfTanV = std::tan(FMath::DegreesToRadians(SafeFovDeg) * 0.5f);
		const float HalfTanH = HalfTanV * SafeAspect;

		const float NearHalfH = SafeNear * HalfTanV;
		const float NearHalfW = SafeNear * HalfTanH;
		const FVector NearCenter = Location + Forward * SafeNear;
		OutCorners[0] = NearCenter - Right * NearHalfW + Up * NearHalfH; // Near TL
		OutCorners[1] = NearCenter + Right * NearHalfW + Up * NearHalfH; // Near TR
		OutCorners[2] = NearCenter + Right * NearHalfW - Up * NearHalfH; // Near BR
		OutCorners[3] = NearCenter - Right * NearHalfW - Up * NearHalfH; // Near BL

		const float FarHalfH = SafeFar * HalfTanV;
		const float FarHalfW = SafeFar * HalfTanH;
		const FVector FarCenter = Location + Forward * SafeFar;
		OutCorners[4] = FarCenter - Right * FarHalfW + Up * FarHalfH; // Far TL
		OutCorners[5] = FarCenter + Right * FarHalfW + Up * FarHalfH; // Far TR
		OutCorners[6] = FarCenter + Right * FarHalfW - Up * FarHalfH; // Far BR
		OutCorners[7] = FarCenter - Right * FarHalfW - Up * FarHalfH; // Far BL
	}

	bool IsPointInsideVolume(const FFrustumPlanes& Volume, const FVector& Point, float Tolerance)
	{
		for (int32 i = 0; i < 6; ++i)
		{
			if (FVector::Dot(Volume.Planes[i].Normal, Point) + Volume.Planes[i].Distance < -Tolerance)
				return false;
		}
		return true;
	}

	bool VolumeMayIntersectActorMeshes(const FFrustumPlanes& Volume, const AActor& Actor, bool bIgnoreFarPlane)
	{
		const uint32 InitialPlaneMask = bIgnoreFarPlane ? (FrustumAllPlanesMask & ~(1u << 5)) : FrustumAllPlanesMask;
		for (UActorComponent* Component : Actor.GetComponents())
		{
			const auto* Mesh = Cast<UStaticMeshComponent>(Component);
			if (!Mesh || Mesh->IsEditorIcon() || !Mesh->GetStaticMesh() || !Mesh->IsShown(true))
				continue;
			uint32 PlaneMask = InitialPlaneMask;
			if (ClassifyBoxInFrustum(Mesh->CalcLocalBounds().GetWorldAABB(Mesh->GetWorldMatrix()), Volume, PlaneMask) !=
				EFrustumTest::Outside)
			{
				return true;
			}
		}
		return false;
	}

	EPhotoExtractStatus ExtractPieceNonDestructive(
		const FPhotoCaptureCandidate& Candidate,
		const FTransform& Anchor,
		const FMatrix& WorldToAnchor,
		const FFrustumPlanes& WorldVolume,
		FPhotoPuzzlePiece& OutPiece,
		FString* OutError,
		FPhotoExtractMetrics* OutMetrics)
	{
		if (OutMetrics)
			*OutMetrics = {};
		if ((Candidate.bEnforceCaptureTargetFlag && !Candidate.bPhotoCaptureTarget) ||
			!Candidate.bCanCapture || !Candidate.bShownInGame || !Candidate.SourceMesh)
			return EPhotoExtractStatus::Excluded;

		const float Determinant = Candidate.MeshToWorld.Determinant();
		if (Determinant == 0.0f || !std::isfinite(Determinant))
			return EPhotoExtractStatus::Excluded;

		uint32 PlaneMask = FrustumAllPlanesMask;
		if (ClassifyBoxInFrustum(Candidate.LocalBounds.GetWorldAABB(Candidate.MeshToWorld), WorldVolume, PlaneMask) ==
			EFrustumTest::Outside)
		{
			return EPhotoExtractStatus::Outside;
		}

		const FFrustumPlanes Local = PhotoAsset::ToLocalVolume(WorldVolume, Candidate.MeshToWorld);
		const FMeshCutSolid* CurrentSolid = Candidate.ExistingSolid;
		const FMeshCutSolidInitResult* InitResult = Candidate.InitialSolidResult;
		FMeshCutSolidInitResult FallbackInit;
		if (!CurrentSolid)
		{
			if (!InitResult)
			{
				FallbackInit = CreateMeshCutSolidFromClosedMesh(*Candidate.SourceMesh);
				InitResult = &FallbackInit;
			}
			CurrentSolid = InitResult->IsValid() ? InitResult->Solid.get() : nullptr;
		}

		if (Candidate.bHasDebugCut)
		{
			const bool bIntersects = CurrentSolid &&
				MeshCutSolidIntersectsVolume(*CurrentSolid, Local.Planes, CaptureClipTolerance);
			if (bIntersects)
			{
				if (OutError)
					*OutError = "Capture blocked - target already cut";
				return EPhotoExtractStatus::Failed;
			}
			return EPhotoExtractStatus::Outside;
		}

		if (!CurrentSolid)
		{
			if (OutError)
				*OutError = (InitResult && !InitResult->ErrorMessage.empty())
					? InitResult->ErrorMessage
					: "Capture failed - unsupported geometry";
			return EPhotoExtractStatus::Failed;
		}

		FMeshCutIntersection Intersection;
		FMeshCutTiming CutTiming;
		const auto Result = IntersectVolumeWithMeshCutSolid(*CurrentSolid, Local.Planes, CaptureClipTolerance,
			Intersection, &CutTiming);
		if (Result == EMeshSubtractResult::Unchanged)
			return EPhotoExtractStatus::Outside;
		if (Result != EMeshSubtractResult::Subtracted && Result != EMeshSubtractResult::Removed)
		{
			if (OutError)
				*OutError = "Capture failed - unsupported geometry";
			return EPhotoExtractStatus::Failed;
		}

		if (OutMetrics)
		{
			OutMetrics->CellsBefore = GetMeshCutSolidCellCount(*CurrentSolid);
			OutMetrics->IntersectionCells = Intersection.Solid ? GetMeshCutSolidCellCount(*Intersection.Solid) : 0;
			OutMetrics->CellCutMs = CutTiming.CellCutMs;
			OutMetrics->BoundaryBuildMs = CutTiming.BoundaryBuildMs;
		}

		OutPiece = FPhotoPuzzlePiece{};
		OutPiece.CapturedMesh = std::move(Intersection.Mesh);
		OutPiece.CapturedSolid = std::move(Intersection.Solid);
		OutPiece.CutMaterialSlot = Intersection.CutMaterialSlot;
		OutPiece.CapturedMeshInPhoto = Candidate.MeshToWorld * WorldToAnchor;
		OutPiece.BoxInPhoto = Candidate.BoxToWorld.GetRelativeTransform(Anchor);
		OutPiece.MeshInBox = Candidate.MeshInBox;
		OutPiece.BoxExtent = Candidate.BoxExtent;
		OutPiece.Mobility = Candidate.Mobility;

		auto Settings = std::make_shared<FBodyInstance>();
		if (Candidate.Body)
			Settings->CopyBodyInstancePropertiesFrom(*Candidate.Body);
		if (Candidate.bBodyValid && Candidate.Mobility == EComponentMobility::Movable)
			Settings->bSimulatePhysics = Candidate.bSimulatePhysics;
		OutPiece.PhysicsSettings = std::move(Settings);

		OutPiece.bPhotoCaptureTarget = Candidate.bPhotoCaptureTarget;
		OutPiece.Materials = Candidate.Materials;
		return EPhotoExtractStatus::Extracted;
	}
}
