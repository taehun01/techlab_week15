#pragma once

#include "Components/SceneComponent.h"
#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/NameTypes.h"
#include "Core/Types.h"
#include "Math/Frustum.h"
#include "Math/Matrix.h"
#include "Math/Transform.h"
#include "Math/Vector.h"
#include "Math/Vector4.h"
#include "Physics/BodyInstance.h"
#include "Render/RenderEnums.h"
#include "Render/StaticMeshData.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

class UMaterial;
class UTexture2D;
struct FMeshCutSolid;
struct FPreCapturedPhoto;
struct FSceneView;

enum class ECapturedActorKind : uint8
{
	StaticMesh,
	Battery,
	PowerPad,
	TV,
	Portal,
	PhotoPickup
};

struct FPhotoCapturedActor
{
	ECapturedActorKind Kind = ECapturedActorKind::StaticMesh;
	EMaterialRenderStyle RenderStyle = EMaterialRenderStyle::Default;
	FTransform ActorInPhoto{};
	FString MeshPath;
	TArray<UMaterial*> Materials;
	bool bUseTriangleMeshCollision = false;
	FName CollisionProfile = FName("BlockAll");
	bool bPhotoCaptureTarget = true;
	bool bUseModernTV = false;
	bool bRequiresPower = true;
	FString SourcePowerTargetName;
	TArray<FString> PoweredTargetNames;
	int32 RequiredBatteryCount = 1;
	float BatteryDetectionRadius = 72.0f;
	float BatteryDetectionHeight = 85.0f;
	bool bGrayscaleBattery = false;
	FName DestinationCameraName;
	FString NextMapPath;
	int32 RequiredPowerSources = 1;
	bool bGrayscaleFrame = false;
	bool bShowLockScreen = false;
	FString PickupPhotoTitle;
	FString PickupPhotoAssetPath;
	TSharedPtr<const FPreCapturedPhoto> PickupPhoto; // 실행 중에만 존재하는 촬영 데이터
	bool bRepeatContainingPhoto = false;
};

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
	// Preserve the source capture flag when the piece is placed.
	bool bPhotoCaptureTarget = true;
	// Optional fallback source mesh path (e.g. "Cube") for external/AI-generated .kphoto assets without Solid.
	FString SourceMeshPath;
};

struct FFrozenPhotoLightData
{
	static constexpr uint32 ShadowMapSize = 4096;
	static constexpr uint32 Legacy2KShadowMapSize = 2048;
	static constexpr uint32 LegacyShadowMapSize = 512;

	// 깊이값 개수에 해당하는 그림자 맵의 한 변 크기를 반환한다.
	static constexpr uint32 GetShadowMapSize(int64 TexelCount)
	{
		if (TexelCount == ShadowMapSize * ShadowMapSize)
			return ShadowMapSize;
		if (TexelCount == Legacy2KShadowMapSize * Legacy2KShadowMapSize)
			return Legacy2KShadowMapSize;
		if (TexelCount == LegacyShadowMapSize * LegacyShadowMapSize)
			return LegacyShadowMapSize;
		return 0;
	}

	bool bEnabled = false;
	// 주 DirectionalLight의 전방 방향 (사진 로컬 좌표계, 정규화).
	FVector LocalDirectionalDirection = FVector(0.0f, 0.0f, -1.0f);
	// 선형 RGB
	FVector DirectionalColor = FVector(1.0f, 1.0f, 1.0f);
	float DirectionalIntensity = 0.0f;
	// 선형 RGB + 강도(w)
	FVector4 AmbientColorIntensity = FVector4(0.0f, 0.0f, 0.0f, 0.0f);
	FMatrix PhotoToShadowClip = FMatrix::Identity;
	TSharedPtr<UTexture2D> ShadowMap;
	TArray<uint16> BakedShadowDepth;
};

struct FPhotoAssetData
{
	static constexpr int32 CurrentVersion = 4;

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
	FFrozenPhotoLightData FrozenLight;
	std::optional<float> RequiredPlacementRoll;
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<FPhotoCapturedActor> CapturedActors;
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
