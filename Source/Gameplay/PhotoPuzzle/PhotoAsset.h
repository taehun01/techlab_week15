#pragma once

#include "Components/SceneComponent.h"
#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/Types.h"
#include "Math/Frustum.h"
#include "Math/Matrix.h"
#include "Math/Transform.h"
#include "Math/Vector.h"
#include "Physics/BodyInstance.h"
#include "Render/StaticMeshData.h"

#include <filesystem>
#include <functional>
#include <memory>

class UMaterial;
struct FMeshCutSolid;
struct FSceneView;

struct FPhotoPuzzlePiece
{
	TArray<UMaterial*> Materials;
	FTransform BoxInPhoto;
	FTransform MeshInBox;
	FVector BoxExtent = FVector(50.0f, 50.0f, 50.0f);
	FStaticMeshData CapturedMesh;
	std::shared_ptr<const FMeshCutSolid> CapturedSolid;
	std::shared_ptr<const FBodyInstance> PhysicsSettings;
	EComponentMobility Mobility = EComponentMobility::Static;
	FMatrix CapturedMeshInPhoto;
	int32 CutMaterialSlot = INDEX_NONE;
	// Preserve the source marker for Lua when the piece is placed.
	bool bPhotoCaptureTarget = true;
	// Optional fallback source mesh path (e.g. "Cube") for external/AI-generated .kphoto assets without Solid.
	FString SourceMeshPath;
};

struct FPhotoAssetData
{
	static constexpr int32 CurrentVersion = 1;

	int32 Version = CurrentVersion;
	float Aspect = 1.5f;
	float NearClip = 10.0f;
	float CaptureMaxDepth = 2000.0f;
	bool bIncludeBackdrop = false;
	FString ThumbnailPath;
	FString BackdropTexturePath;
	FFrustumPlanes VolumeInPhoto{};
	FMatrix PhotoToClip = FMatrix::Identity;
	FStaticMeshData BackdropMesh;
	TArray<FPhotoPuzzlePiece> Pieces;
};

struct FPhotoAssetMetadata
{
	int32 Version = FPhotoAssetData::CurrentVersion;
	float Aspect = 1.5f;
	bool bIncludeBackdrop = false;
	FString ThumbnailPath;
	FString BackdropTexturePath;
};

namespace PhotoAsset
{
using FMeshSourceResolver = std::function<bool(const FString& MeshPath, FStaticMeshData& OutMesh)>;

FString NormalizeAssetPath(const FString& Path);
FString DeriveThumbnailPath(const FString& PhotoAssetPath);
FString DeriveBackdropTexturePath(const FString& PhotoAssetPath);
std::filesystem::path ResolveDiskPath(const FString& AssetPath);

float ComputeDefaultPhotoVerticalFovDeg(float PlayerCameraVFovDeg = 60.0f, float FrameHeightFraction = 0.8f);
FMatrix BuildDefaultPhotoToClip(float Aspect, float NearClip = 10.0f, float FarClip = 100000.0f,
	float VerticalFovDeg = 0.0f);
FFrustumPlanes BuildDefaultPhotoVolume(const FMatrix& PhotoToClip, float NearClip, float CaptureMaxDepth);
FPlane ToLocalPlane(const FPlane& Plane, const FMatrix& LocalToWorld);
FFrustumPlanes ToLocalVolume(const FFrustumPlanes& Volume, const FMatrix& LocalToWorld);
FStaticMeshData BuildBackdropMeshData(const FMatrix& PhotoToClip, const FVector& LocalForward, float FarDepth);
bool BuildPreviewSceneView(const FPhotoAssetData& Asset, uint32 Width, uint32 Height, FSceneView& OutView);
bool ApplyStandaloneBakeOutputs(FPhotoAssetData& InOutAsset, const FString& AssetPath);

bool SaveToBytes(const FPhotoAssetData& Asset, TArray<uint8>& OutBytes, FString* OutError = nullptr);
bool LoadFromBytes(const TArray<uint8>& Bytes, FPhotoAssetData& OutAsset, const FString& SourceAssetPath = {},
	FString* OutError = nullptr, const FMeshSourceResolver& MeshResolver = {});

bool SaveToFile(const FPhotoAssetData& Asset, const FString& AssetPath, FString* OutError = nullptr);
bool LoadFromFile(const FString& AssetPath, FPhotoAssetData& OutAsset, FString* OutError = nullptr,
	const FMeshSourceResolver& MeshResolver = {});
bool ReadMetadataFromFile(const FString& AssetPath, FPhotoAssetMetadata& OutMetadata, FString* OutError = nullptr);
}
