#pragma once

#include "Camera/PlayerCameraManager.h"
#include "Components/SceneComponent.h"
#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/Types.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Math/Box.h"
#include "Math/Frustum.h"
#include "Math/Matrix.h"
#include "Math/Rotator.h"
#include "Math/Transform.h"
#include "Math/Vector.h"
#include "Physics/BodyInstance.h"
#include "Render/StaticMeshData.h"

class AActor;
class UMaterial;
struct FMeshCutSolid;
struct FMeshCutSolidInitResult;

namespace PhotoCaptureCameraMath
{
	inline constexpr float DefaultPlayerCameraVerticalFovDeg = 60.0f;
	inline constexpr float DefaultFrameHeightOnScreen = 0.8f;
	inline constexpr float Landscape3x2Aspect = 1.5f;
	inline constexpr float Portrait3x4Aspect = 0.75f;
	inline constexpr float CaptureClipTolerance = 0.001f;

	struct FPhotoCaptureCandidate
	{
		const FStaticMeshData* SourceMesh = nullptr;
		const FMeshCutSolid* ExistingSolid = nullptr;
		const FMeshCutSolidInitResult* InitialSolidResult = nullptr;
		FBox LocalBounds{};
		FMatrix MeshToWorld = FMatrix::Identity;
		FTransform BoxToWorld{};
		FTransform MeshInBox{};
		FVector BoxExtent = FVector(50.0f, 50.0f, 50.0f);
		EComponentMobility Mobility = EComponentMobility::Static;
		const FBodyInstance* Body = nullptr;
		bool bBodyValid = false;
		bool bSimulatePhysics = false;
		TArray<UMaterial*> Materials;
		bool bPhotoCaptureTarget = false;
		bool bEnforceCaptureTargetFlag = true;
		bool bCanCapture = true;
		bool bShownInGame = true;
		bool bHasDebugCut = false;
	};

	struct FPhotoExtractMetrics
	{
		int32 CellsBefore = 0;
		int32 IntersectionCells = 0;
		double CellCutMs = 0.0;
		double BoundaryBuildMs = 0.0;
	};

	enum class EPhotoExtractStatus : uint8
	{
		Excluded,
		Outside,
		Extracted,
		Failed
	};

	float ResolveAspectRatio(int32 PresetIndex, float CustomAspect);
	void ComputeCaptureResolution(int32 CaptureWidth, float Aspect, uint32& OutWidth, uint32& OutHeight);
	float ComputeCroppedVerticalFovDeg(
		float PlayerCameraVFovDeg = DefaultPlayerCameraVerticalFovDeg,
		float FrameHeightFraction = DefaultFrameHeightOnScreen);
	FString EnsurePhotoAssetExtension(const FString& RawAssetPath);

	FMinimalViewInfo BuildCaptureView(
		const FVector& Location,
		const FRotator& Rotation,
		float Aspect,
		float NearClip,
		float FarClip,
		float VerticalFovDeg);

	FFrustumPlanes BuildWorldCaptureVolume(const FMinimalViewInfo& POV, float CaptureMaxDepth);

	void ComputeFrustumCornersWorld(
		const FVector& Location,
		const FRotator& Rotation,
		float Aspect,
		float NearClip,
		float CaptureMaxDepth,
		float VerticalFovDeg,
		FVector OutCorners[8]);

	bool IsPointInsideVolume(const FFrustumPlanes& Volume, const FVector& Point, float Tolerance = 18.0f);
	bool VolumeMayIntersectActorMeshes(const FFrustumPlanes& Volume, const AActor& Actor, bool bIgnoreFarPlane = false);

	EPhotoExtractStatus ExtractPieceNonDestructive(
		const FPhotoCaptureCandidate& Candidate,
		const FTransform& Anchor,
		const FMatrix& WorldToAnchor,
		const FFrustumPlanes& WorldVolume,
		FPhotoPuzzlePiece& OutPiece,
		FString* OutError = nullptr,
		FPhotoExtractMetrics* OutMetrics = nullptr);
}
