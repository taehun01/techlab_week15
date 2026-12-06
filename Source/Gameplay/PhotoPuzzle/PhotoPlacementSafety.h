#pragma once

#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/Types.h"
#include "Math/Vector.h"

#include <span>

class AActor;
class FName;
class FPhysScene;
class UBodySetup;
class UPrimitiveComponent;
class UWorld;
struct FBodyInstance;
struct FTransform;

namespace PhotoPlacementSafety
{
	enum class EPlacementEscapeStatus : uint8
	{
		Clear,
		PushedOut,
		Blocked
	};

	struct FPlayerCapsuleParams
	{
		FVector Center = FVector::ZeroVector;
		float Radius = 35.0f;
		float HalfHeight = 100.0f;
		const AActor* IgnoreActor = nullptr;
		FVector PreferredHorizontalForward = FVector(1.0f, 0.0f, 0.0f);
	};

	struct FPlacementEscapeSettings
	{
		float MaxUpwardDistance = 220.0f;
		float MaxHorizontalDistance = 250.0f;
		float FootStepUpPreferenceHeight = 45.0f;
		float SafeClearance = 0.8f;
		float WorldQueryInset = 0.05f;
		float ScanStep = 10.0f;
		int32 BinarySearchSteps = 8;
		int32 RadialDirections = 16;
	};

	struct FPlacementEscapeResult
	{
		EPlacementEscapeStatus Status = EPlacementEscapeStatus::Clear;
		FVector SafeLocation = FVector::ZeroVector;
		float DisplacementDistance = 0.0f;
		FString BlockedReason;

		bool IsAllowed() const { return Status != EPlacementEscapeStatus::Blocked; }
		bool RequiresMove() const { return Status == EPlacementEscapeStatus::PushedOut; }
	};

	class FStagedPlacementColliders
	{
	public:
		FStagedPlacementColliders();
		~FStagedPlacementColliders();

		FStagedPlacementColliders(const FStagedPlacementColliders&) = delete;
		FStagedPlacementColliders& operator=(const FStagedPlacementColliders&) = delete;
		FStagedPlacementColliders(FStagedPlacementColliders&&) = delete;
		FStagedPlacementColliders& operator=(FStagedPlacementColliders&&) = delete;

		void Reset();
		int32 AddBoxCollider(
			FPhysScene& PhysScene,
			const FTransform& Pose,
			const FVector& HalfExtent,
			const FName& CollisionProfile);
		int32 AddMeshCollider(
			FPhysScene& PhysScene,
			const FTransform& Pose,
			UBodySetup* Setup,
			const FName& CollisionProfile,
			const FBodyInstance* Settings = nullptr,
			UBodySetup* FallbackSetup = nullptr);
		int32 AddConvexHullsCollider(
			FPhysScene& PhysScene,
			const FTransform& Pose,
			const TArray<TArray<FVector>>& Hulls,
			const FName& CollisionProfile,
			const FBodyInstance* Settings = nullptr);
		void SetColliderTransform(int32 Index, const FTransform& Pose);
		void AppendBodyPtrs(TArray<const FBodyInstance*>& OutBodies) const;
		const FPhysScene* GetBoundScene() const { return BoundScene; }

	private:
		int32 InitBodyWithSetup(
			FPhysScene& PhysScene,
			const FTransform& Pose,
			UBodySetup* Setup,
			const FName& CollisionProfile,
			const FBodyInstance* Settings);

		const FPhysScene* BoundScene = nullptr;
		TArray<TUniquePtr<UBodySetup>> OwnedSetups;
		TArray<TUniquePtr<FBodyInstance>> Bodies;
	};

	bool DoesCapsuleOverlapWorld(
		const UWorld& World,
		const FVector& Center,
		float Radius,
		float HalfHeight,
		const AActor* IgnoreActor,
		std::span<const UPrimitiveComponent* const> IgnoredComponents);

	bool DoesCapsuleOverlapBodies(
		const FVector& Center,
		float Radius,
		float HalfHeight,
		std::span<const FBodyInstance* const> Bodies);

	FPlacementEscapeResult ResolvePlayerPlacementEscape(
		const UWorld& World,
		const FPlayerCapsuleParams& Capsule,
		std::span<const FBodyInstance* const> IncomingBlockingBodies,
		std::span<const FBodyInstance* const> WorldReplacementBodies = {},
		std::span<const UPrimitiveComponent* const> IgnoredWorldComponents = {},
		const FPlacementEscapeSettings& Settings = {});
}
