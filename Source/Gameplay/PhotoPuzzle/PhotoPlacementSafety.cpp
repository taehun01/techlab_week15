#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPlacementSafety.h"

#include "Collision/CollisionProfile.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Physics/BodyInstance.h"
#include "Physics/BodySetup.h"
#include "Physics/PhysScene.h"
#include "Physics/PhysicsFilter.h"
#include "Physics/PhysicsMath.h"

#include <PxPhysicsAPI.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
physx::PxCapsuleGeometry MakePxCapsule(float Radius, float HalfHeight)
{
	const float ClampedRadius = std::max(1.0f, Radius);
	const float HalfSegment = std::max(0.0f, HalfHeight - ClampedRadius);
	return physx::PxCapsuleGeometry(ClampedRadius, HalfSegment);
}

physx::PxTransform MakePxCapsulePose(const FVector& Center)
{
	return physx::PxTransform(
		PhysicsMath::ToPx(Center),
		physx::PxQuat(-physx::PxHalfPi, physx::PxVec3(0.0f, 1.0f, 0.0f)));
}

FCollisionQueryParams BuildWorldQueryParams(
	const AActor* IgnoreActor,
	std::span<const UPrimitiveComponent* const> IgnoredComponents,
	bool bFindInitialOverlaps)
{
	FCollisionQueryParams Params(IgnoreActor);
	Params.bFindInitialOverlaps = bFindInitialOverlaps;
	for (const UPrimitiveComponent* Comp : IgnoredComponents)
	{
		if (Comp)
			Params.AddIgnoredComponent(Comp);
	}
	return Params;
}

template <typename CallbackFn>
void ForEachBlockingShape(const FBodyInstance* Body, CallbackFn&& Callback)
{
	if (!Body || !Body->IsValidBodyInstance())
		return;
	if (Body->CollisionEnabled == ECollisionEnabled::NoCollision ||
		Body->GetResponseToChannel(ECC_Pawn) != ECR_Block)
		return;

	const physx::PxRigidActor* Actor = Body->GetActor();
	if (!Actor)
		return;

	const physx::PxTransform ActorPose = Actor->getGlobalPose();
	const physx::PxU32 ShapeCount = Actor->getNbShapes();
	for (physx::PxU32 Index = 0; Index < ShapeCount; ++Index)
	{
		physx::PxShape* Shape = nullptr;
		Actor->getShapes(&Shape, 1, Index);
		if (!Shape || !Shape->getFlags().isSet(physx::PxShapeFlag::eSCENE_QUERY_SHAPE))
			continue;
		if (PhysicsFilter::GetResponse(Shape->getQueryFilterData(), ECC_Pawn) != ECR_Block)
			continue;
		const physx::PxTransform ShapeWorldPose = ActorPose * Shape->getLocalPose();
		if (!Callback(*Shape, ShapeWorldPose))
			return;
	}
}

bool DoesCapsuleOverlapBodiesImpl(
	const FVector& Center,
	float Radius,
	float HalfHeight,
	std::span<const FBodyInstance* const> Bodies)
{
	if (Bodies.empty())
		return false;
	const physx::PxCapsuleGeometry CapsuleGeom = MakePxCapsule(Radius, HalfHeight);
	const physx::PxTransform CapsulePose = MakePxCapsulePose(Center);
	if (!CapsuleGeom.isValid() || !CapsulePose.isValid())
		return false;

	bool bOverlaps = false;
	for (const FBodyInstance* Body : Bodies)
	{
		ForEachBlockingShape(Body, [&](const physx::PxShape& Shape, const physx::PxTransform& ShapeWorldPose)
		{
			if (physx::PxGeometryQuery::overlap(CapsuleGeom, CapsulePose, Shape.getGeometry().any(), ShapeWorldPose))
			{
				bOverlaps = true;
				return false;
			}
			return true;
		});
		if (bOverlaps)
			return true;
	}
	return false;
}

struct FPlacementSafetyContext
{
	const UWorld& World;
	const PhotoPlacementSafety::FPlayerCapsuleParams& Capsule;
	std::span<const FBodyInstance* const> IncomingBlockingBodies;
	std::span<const FBodyInstance* const> WorldReplacementBodies;
	std::span<const UPrimitiveComponent* const> IgnoredWorldComponents;
	const PhotoPlacementSafety::FPlacementEscapeSettings& Settings;
};

bool CanReachPosition(
	const FPlacementSafetyContext& Ctx,
	const FVector& Origin,
	const FVector& Target)
{
	const FVector Delta = Target - Origin;
	const float Length = Delta.Size();
	if (Length <= KINDA_SMALL_NUMBER)
		return true;

	const float Inset = std::max(Ctx.Settings.WorldQueryInset, 0.1f);
	const float SweepRadius = std::max(1.0f, Ctx.Capsule.Radius - Inset);
	const float SweepHalfHeight = std::max(SweepRadius, Ctx.Capsule.HalfHeight - Inset);

	FHitResult Hit(1.0f);
	const FCollisionQueryParams Params = BuildWorldQueryParams(
		Ctx.Capsule.IgnoreActor, Ctx.IgnoredWorldComponents, false);
	if (Ctx.World.SweepSingleByChannel(
			Hit,
			Origin,
			Target,
			FQuat::Identity(),
			ECC_Pawn,
			FCollisionShape::MakeCapsule(SweepRadius, SweepHalfHeight),
			Params))
	{
		return false;
	}

	if (!Ctx.WorldReplacementBodies.empty())
	{
		const physx::PxCapsuleGeometry CapsuleGeom = MakePxCapsule(SweepRadius, SweepHalfHeight);
		const physx::PxTransform OriginPose = MakePxCapsulePose(Origin);
		const physx::PxVec3 UnitDir = PhysicsMath::ToPx(Delta / Length);
		bool bBlockedByReplacement = false;
		for (const FBodyInstance* Body : Ctx.WorldReplacementBodies)
		{
			ForEachBlockingShape(Body, [&](const physx::PxShape& Shape, const physx::PxTransform& ShapeWorldPose)
			{
				physx::PxSweepHit SweepHit;
				if (physx::PxGeometryQuery::sweep(
						UnitDir,
						Length,
						CapsuleGeom,
						OriginPose,
						Shape.getGeometry().any(),
						ShapeWorldPose,
						SweepHit,
						physx::PxHitFlag::eDEFAULT))
				{
					if (!SweepHit.hadInitialOverlap() && SweepHit.distance < Length)
					{
						bBlockedByReplacement = true;
						return false;
					}
				}
				return true;
			});
			if (bBlockedByReplacement)
				return false;
		}
	}

	return true;
}

bool IsCapsuleSafeAt(
	const FPlacementSafetyContext& Ctx,
	const FVector& Candidate)
{
	if (DoesCapsuleOverlapBodiesImpl(Candidate, Ctx.Capsule.Radius, Ctx.Capsule.HalfHeight, Ctx.IncomingBlockingBodies))
		return false;

	const float Inset = std::clamp(Ctx.Settings.WorldQueryInset, 0.0f, Ctx.Capsule.Radius * 0.1f);
	const float WorldRadius = std::max(1.0f, Ctx.Capsule.Radius - Inset);
	const float WorldHalfHeight = std::max(WorldRadius, Ctx.Capsule.HalfHeight - Inset);

	if (DoesCapsuleOverlapBodiesImpl(Candidate, WorldRadius, WorldHalfHeight, Ctx.WorldReplacementBodies))
		return false;

	return !PhotoPlacementSafety::DoesCapsuleOverlapWorld(
		Ctx.World, Candidate, WorldRadius, WorldHalfHeight, Ctx.Capsule.IgnoreActor, Ctx.IgnoredWorldComponents);
}

bool TryAcceptSafeCandidate(
	const FPlacementSafetyContext& Ctx,
	const FVector& Direction,
	float Distance,
	FVector& OutSafeLocation,
	float& OutDisplacement)
{
	const FVector Candidate = Ctx.Capsule.Center + Direction * Distance;
	if (!CanReachPosition(Ctx, Ctx.Capsule.Center, Candidate) || !IsCapsuleSafeAt(Ctx, Candidate))
		return false;
	OutSafeLocation = Candidate;
	OutDisplacement = Distance;
	return true;
}

bool TryFindMinimumSafeAlongDirection(
	const FPlacementSafetyContext& Ctx,
	const FVector& Direction,
	float MaxDistance,
	FVector& OutSafeLocation,
	float& OutDisplacement)
{
	if (MaxDistance <= KINDA_SMALL_NUMBER)
		return false;

	const float Step = std::max(1.0f, Ctx.Settings.ScanStep);
	float PrevDist = 0.0f;
	float FirstSafeDist = -1.0f;

	for (float Dist = Step; Dist <= MaxDistance + 1e-3f; Dist += Step)
	{
		const float ClampedDist = std::min(Dist, MaxDistance);
		const FVector Candidate = Ctx.Capsule.Center + Direction * ClampedDist;
		if (!CanReachPosition(Ctx, Ctx.Capsule.Center, Candidate))
			break;
		if (IsCapsuleSafeAt(Ctx, Candidate))
		{
			FirstSafeDist = ClampedDist;
			break;
		}
		PrevDist = ClampedDist;
		if (ClampedDist >= MaxDistance)
			break;
	}

	if (FirstSafeDist < 0.0f)
		return false;

	float Lo = PrevDist;
	float Hi = FirstSafeDist;
	const int32 Steps = std::max(1, Ctx.Settings.BinarySearchSteps);
	for (int32 Iter = 0; Iter < Steps; ++Iter)
	{
		const float Mid = 0.5f * (Lo + Hi);
		const FVector MidPos = Ctx.Capsule.Center + Direction * Mid;
		if (IsCapsuleSafeAt(Ctx, MidPos))
			Hi = Mid;
		else
			Lo = Mid;
	}

	const float DesiredClearDist = std::min(MaxDistance, Hi + std::max(0.0f, Ctx.Settings.SafeClearance));
	return TryAcceptSafeCandidate(Ctx, Direction, DesiredClearDist, OutSafeLocation, OutDisplacement) ||
		TryAcceptSafeCandidate(Ctx, Direction, Hi, OutSafeLocation, OutDisplacement);
}
}

namespace PhotoPlacementSafety
{
FStagedPlacementColliders::FStagedPlacementColliders() = default;

FStagedPlacementColliders::~FStagedPlacementColliders()
{
	Reset();
}

void FStagedPlacementColliders::Reset()
{
	for (TUniquePtr<FBodyInstance>& Body : Bodies)
	{
		if (Body)
			Body->TermBody();
	}
	Bodies.Reset();
	OwnedSetups.Reset();
	BoundScene = nullptr;
}

int32 FStagedPlacementColliders::InitBodyWithSetup(
	FPhysScene& PhysScene,
	const FTransform& Pose,
	UBodySetup* Setup,
	const FName& CollisionProfile,
	const FBodyInstance* Settings)
{
	if (!Setup || !Setup->HasCollisionGeometry())
		return INDEX_NONE;

	auto Body = MakeUnique<FBodyInstance>();
	if (Settings)
		Body->CopyBodyInstancePropertiesFrom(*Settings);
	else
		Body->SetCollisionProfileName(CollisionProfile);
	Body->bSimulatePhysics = false;

	if (Body->CollisionEnabled == ECollisionEnabled::NoCollision)
		return INDEX_NONE;
	if (!Body->InitBody(Setup, Pose, nullptr, PhysScene, false))
		return INDEX_NONE;

	if (Bodies.IsEmpty())
		BoundScene = &PhysScene;
	const int32 Index = Bodies.Num();
	Bodies.Add(std::move(Body));
	return Index;
}

int32 FStagedPlacementColliders::AddBoxCollider(
	FPhysScene& PhysScene,
	const FTransform& Pose,
	const FVector& HalfExtent,
	const FName& CollisionProfile)
{
	TUniquePtr<UBodySetup> Setup(NewObject<UBodySetup>());
	if (!Setup)
		return INDEX_NONE;

	FKBoxElem Box;
	Box.X = std::max(HalfExtent.X * 2.0f, 0.01f);
	Box.Y = std::max(HalfExtent.Y * 2.0f, 0.01f);
	Box.Z = std::max(HalfExtent.Z * 2.0f, 0.01f);
	Setup->AggGeom.BoxElems.Add(Box);

	const int32 Index = InitBodyWithSetup(PhysScene, Pose, Setup.get(), CollisionProfile, nullptr);
	if (Index != INDEX_NONE)
		OwnedSetups.Add(std::move(Setup));
	return Index;
}

int32 FStagedPlacementColliders::AddMeshCollider(
	FPhysScene& PhysScene,
	const FTransform& Pose,
	UBodySetup* Setup,
	const FName& CollisionProfile,
	const FBodyInstance* Settings,
	UBodySetup* FallbackSetup)
{
	const int32 Index = InitBodyWithSetup(PhysScene, Pose, Setup, CollisionProfile, Settings);
	if (Index != INDEX_NONE)
		return Index;
	if (FallbackSetup && FallbackSetup != Setup)
		return InitBodyWithSetup(PhysScene, Pose, FallbackSetup, CollisionProfile, Settings);
	return INDEX_NONE;
}

int32 FStagedPlacementColliders::AddConvexHullsCollider(
	FPhysScene& PhysScene,
	const FTransform& Pose,
	const TArray<TArray<FVector>>& Hulls,
	const FName& CollisionProfile,
	const FBodyInstance* Settings)
{
	if (Hulls.IsEmpty())
		return INDEX_NONE;

	TUniquePtr<UBodySetup> Setup(NewObject<UBodySetup>());
	if (!Setup)
		return INDEX_NONE;

	for (const TArray<FVector>& Hull : Hulls)
	{
		if (Hull.Num() < 4)
			continue;
		FKConvexElem Elem;
		Elem.VertexData = Hull;
		Setup->AggGeom.ConvexElems.Add(std::move(Elem));
	}
	if (Setup->AggGeom.ConvexElems.IsEmpty())
		return INDEX_NONE;

	const int32 Index = InitBodyWithSetup(PhysScene, Pose, Setup.get(), CollisionProfile, Settings);
	if (Index != INDEX_NONE)
		OwnedSetups.Add(std::move(Setup));
	return Index;
}

void FStagedPlacementColliders::SetColliderTransform(int32 Index, const FTransform& Pose)
{
	if (Bodies.IsValidIndex(Index) && Bodies[Index])
		Bodies[Index]->SetBodyTransform(Pose, true);
}

void FStagedPlacementColliders::AppendBodyPtrs(TArray<const FBodyInstance*>& OutBodies) const
{
	OutBodies.Reserve(OutBodies.Num() + Bodies.Num());
	for (const TUniquePtr<FBodyInstance>& Body : Bodies)
	{
		if (Body)
			OutBodies.Add(Body.get());
	}
}

bool DoesCapsuleOverlapWorld(
	const UWorld& World,
	const FVector& Center,
	float Radius,
	float HalfHeight,
	const AActor* IgnoreActor,
	std::span<const UPrimitiveComponent* const> IgnoredComponents)
{
	TArray<FOverlapResult> Overlaps;
	const FCollisionQueryParams Params = BuildWorldQueryParams(IgnoreActor, IgnoredComponents, true);
	return World.OverlapMultiByChannel(
		Overlaps,
		Center,
		FQuat::Identity(),
		ECC_Pawn,
		FCollisionShape::MakeCapsule(std::max(1.0f, Radius), std::max(1.0f, HalfHeight)),
		Params);
}

bool DoesCapsuleOverlapBodies(
	const FVector& Center,
	float Radius,
	float HalfHeight,
	std::span<const FBodyInstance* const> Bodies)
{
	return DoesCapsuleOverlapBodiesImpl(Center, Radius, HalfHeight, Bodies);
}

FPlacementEscapeResult ResolvePlayerPlacementEscape(
	const UWorld& World,
	const FPlayerCapsuleParams& Capsule,
	std::span<const FBodyInstance* const> IncomingBlockingBodies,
	std::span<const FBodyInstance* const> WorldReplacementBodies,
	std::span<const UPrimitiveComponent* const> IgnoredWorldComponents,
	const FPlacementEscapeSettings& Settings)
{
	FPlacementEscapeResult Result;
	Result.SafeLocation = Capsule.Center;

	if (!DoesCapsuleOverlapBodiesImpl(Capsule.Center, Capsule.Radius, Capsule.HalfHeight, IncomingBlockingBodies))
		return Result;

	const physx::PxCapsuleGeometry CapsuleGeom = MakePxCapsule(Capsule.Radius, Capsule.HalfHeight);
	const physx::PxTransform CapsulePose = MakePxCapsulePose(Capsule.Center);
	float MaxOverlapTopZ = Capsule.Center.Z - Capsule.HalfHeight;

	std::vector<FVector> HorizDirections;
	auto AddHorizDirection = [&HorizDirections](const FVector& Raw)
	{
		FVector Dir(Raw.X, Raw.Y, 0.0f);
		const float LenSq = Dir.SizeSquared();
		if (LenSq <= SMALL_NUMBER)
			return;
		Dir = Dir / std::sqrt(LenSq);
		for (const FVector& Existing : HorizDirections)
		{
			if (FVector::Dot(Existing, Dir) > 0.995f)
				return;
		}
		HorizDirections.push_back(Dir);
	};

	for (const FBodyInstance* Body : IncomingBlockingBodies)
	{
		ForEachBlockingShape(Body, [&](const physx::PxShape& Shape, const physx::PxTransform& ShapeWorldPose)
		{
			const physx::PxGeometry& Geom = Shape.getGeometry().any();
			if (physx::PxGeometryQuery::overlap(CapsuleGeom, CapsulePose, Geom, ShapeWorldPose))
			{
				const physx::PxBounds3 Bounds = physx::PxGeometryQuery::getWorldBounds(Geom, ShapeWorldPose, 1.0f);
				if (std::isfinite(Bounds.maximum.z))
					MaxOverlapTopZ = std::max(MaxOverlapTopZ, Bounds.maximum.z);

				physx::PxVec3 MtdDir(0.0f);
				physx::PxF32 MtdDepth = 0.0f;
				if (physx::PxGeometryQuery::computePenetration(MtdDir, MtdDepth, CapsuleGeom, CapsulePose, Geom, ShapeWorldPose))
				{
					AddHorizDirection(PhysicsMath::FromPx(MtdDir));
					AddHorizDirection(-PhysicsMath::FromPx(MtdDir));
				}

				if (Bounds.isFinite())
				{
					const physx::PxVec3 ShapeCenter = Bounds.getCenter();
					AddHorizDirection(Capsule.Center - PhysicsMath::FromPx(ShapeCenter));
				}
			}
			return true;
		});
	}

	AddHorizDirection(Capsule.PreferredHorizontalForward);
	AddHorizDirection(-Capsule.PreferredHorizontalForward);
	const int32 RadialCount = std::max(4, Settings.RadialDirections);
	for (int32 i = 0; i < RadialCount; ++i)
	{
		const float Angle = (2.0f * PI * static_cast<float>(i)) / static_cast<float>(RadialCount);
		AddHorizDirection(FVector(std::cos(Angle), std::sin(Angle), 0.0f));
	}

	const FPlacementSafetyContext Ctx{
		World, Capsule, IncomingBlockingBodies, WorldReplacementBodies, IgnoredWorldComponents, Settings};

	const float UpwardSearchLimit = std::min(
		Settings.MaxUpwardDistance,
		std::max(Settings.ScanStep, MaxOverlapTopZ - (Capsule.Center.Z - Capsule.HalfHeight) + Settings.SafeClearance + Settings.ScanStep));

	FVector BestUpLocation = Capsule.Center;
	float BestUpDistance = std::numeric_limits<float>::max();
	const bool bHasUp = TryFindMinimumSafeAlongDirection(
		Ctx,
		FVector(0.0f, 0.0f, 1.0f),
		UpwardSearchLimit,
		BestUpLocation,
		BestUpDistance);

	FVector BestHorizLocation = Capsule.Center;
	float BestHorizDistance = std::numeric_limits<float>::max();
	bool bHasHoriz = false;
	for (const FVector& Dir : HorizDirections)
	{
		const float Limit = bHasHoriz
			? std::min(Settings.MaxHorizontalDistance, BestHorizDistance)
			: Settings.MaxHorizontalDistance;
		FVector CandidateLoc;
		float CandidateDist = 0.0f;
		if (TryFindMinimumSafeAlongDirection(Ctx, Dir, Limit, CandidateLoc, CandidateDist) &&
			CandidateDist < BestHorizDistance)
		{
			bHasHoriz = true;
			BestHorizDistance = CandidateDist;
			BestHorizLocation = CandidateLoc;
		}
	}

	const bool bOverlapOnlyLowerHalf = MaxOverlapTopZ <= Capsule.Center.Z;
	if (bHasUp && (!bHasHoriz || BestUpDistance <= BestHorizDistance ||
		(bOverlapOnlyLowerHalf && BestUpDistance <= Settings.FootStepUpPreferenceHeight)))
	{
		Result.Status = EPlacementEscapeStatus::PushedOut;
		Result.SafeLocation = BestUpLocation;
		Result.DisplacementDistance = BestUpDistance;
		return Result;
	}

	if (bHasHoriz)
	{
		Result.Status = EPlacementEscapeStatus::PushedOut;
		Result.SafeLocation = BestHorizLocation;
		Result.DisplacementDistance = BestHorizDistance;
		return Result;
	}

	Result.Status = EPlacementEscapeStatus::Blocked;
	Result.BlockedReason = "Placement blocked - no safe space for player";
	return Result;
}
}
