#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/CatActor.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "Animation/AnimGraphInstance.h"
#include "Animation/AnimNode_SequencePlayer.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Asset/AssetManager.h"
#include "Asset/AssetUtils.h"
#include "Camera/CameraComponent.h"
#include "Collision/CollisionTypes.h"
#include "Collision/HitResult.h"
#include "Components/CapsuleComponent.h"
#include "Components/PathFollowingComponent.h"
#include "Core/Misc/Paths.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Navigation/NavigationSystem.h"
#include "Navigation/NavigationTypes.h"
#include "Render/Material.h"
#include "Render/SkeletalMesh.h"
#include "Script/LuaScriptInstance.h"
#include "Script/LuaScriptManager.h"
#include <cmath>
#include <filesystem>

namespace
{
	FVector Flatten(const FVector& V)
	{
		return FVector(V.X, V.Y, 0.0f).GetSafeNormal();
	}

	FVector OriginOf(const FMatrix& M)
	{
		return M.TransformPosition(FVector::ZeroVector);
	}
}

bool UCatMeshComponent::CacheBones() const
{
	if (HeadIndex >= 0)
		return true;

	const int32 Head = FindBoneIndex("head");
	NeckIndex = FindBoneIndex("neck");
	PelvisIndex = FindBoneIndex("pelvis");
	if (Head < 0 || NeckIndex < 0 || PelvisIndex < 0)
		return false;

	// 이 모델은 머리가 몸 정면에서 옆으로 꺾여 있다. 얼굴 앞에 놓인 look 본이 있으면 머리 → look 방향을 얼굴로 쓰고,
	// 없으면 몸 정면(골반 → 목의 수평 방향)을 쓴다. 그 방향을 머리 로컬 공간으로 옮겨 둔다
	const TArray<FBoneInfo>& Bones = GetBones();
	const FVector PelvisBind = OriginOf(Bones[PelvisIndex].InverseBindPose.Inverse());
	const FVector NeckBind = OriginOf(Bones[NeckIndex].InverseBindPose.Inverse());
	const FVector HeadBind = OriginOf(Bones[Head].InverseBindPose.Inverse());
	const FVector BodyBindForward = Flatten(NeckBind - PelvisBind);
	if (BodyBindForward.SizeSquared() >= KINDA_SMALL_NUMBER)
		MeshForwardYawOffsetDegrees = FMath::RadiansToDegrees(std::atan2(BodyBindForward.Y, BodyBindForward.X));
	const int32 Look = FindBoneIndex("look");
	const FVector FaceBind = Look >= 0 ? Flatten(OriginOf(Bones[Look].InverseBindPose.Inverse()) - HeadBind) : BodyBindForward;
	HeadLocalForward = Bones[Head].InverseBindPose.TransformVector(FaceBind).GetSafeNormal();
	HeadIndex = Head;
	return true;
}

float UCatMeshComponent::GetMeshForwardYawOffsetDegrees() const
{
	if (!CacheBones())
		return 0.0f;
	return MeshForwardYawOffsetDegrees;
}

void UCatMeshComponent::PostEvaluateAnimation(float DeltaTime)
{
	if (!CacheBones())
		return;

	// 이번 프레임 애니메이션 포즈의 컴포넌트 공간 행렬을 먼저 만든다
	RefreshBoneTransforms();

	// 쳐다보지 않을 때의 머리 기본 회전: 위쪽 축으로 HeadRestYaw만큼 늘 돌려 둔다
	const int32 Parent = GetBones()[HeadIndex].ParentIndex;
	const FMatrix ParentInverse = GetBoneComponentMatrix(Parent).Inverse();
	const FVector ParentUp = ParentInverse.TransformVector(FVector(0, 0, 1)).GetSafeNormal();
	FTransform Local = GetBoneLocalTransform(HeadIndex);
	Local.Rotation = (FQuat::MakeFromAxisAngle(ParentUp, FMath::DegreesToRadians(HeadRestYaw)) * Local.Rotation).Normalized();

	const FVector HeadPos = OriginOf(GetBoneComponentMatrix(HeadIndex));
	float TargetWeight = 0.0f;

	UWorld* World = GetWorld();
	if (APawn* Player = World ? World->GetPlayerPawn() : nullptr)
	{
		FVector Eye = Player->GetActorLocation();
		if (auto* Character = Cast<APhotoPuzzleCharacter>(Player))
			Eye = Character->GetEyeCamera()->GetWorldLocation();

		const FMatrix WorldMatrix = GetWorldMatrix();
		const FVector ToEye = WorldMatrix.Inverse().TransformPosition(Eye) - HeadPos;
		const FVector BodyForward = Flatten(OriginOf(GetBoneComponentMatrix(NeckIndex)) - OriginOf(GetBoneComponentMatrix(PelvisIndex)));
		const float BodyAngle = FMath::RadiansToDegrees(std::acos(FMath::Clamp(BodyForward.Dot(Flatten(ToEye)), -1.0f, 1.0f)));
		const float Distance = FVector::Distance(Eye, WorldMatrix.TransformPosition(HeadPos));

		if (Distance <= LookRadius && BodyAngle <= MaxBodyAngle)
		{
			TargetWeight = 1.0f;
			LastLookDirection = ToEye.GetSafeNormal();
		}
	}

	LookWeight += (TargetWeight - LookWeight) * FMath::Clamp(DeltaTime * BlendSpeed, 0.0f, 1.0f);
	if (LookWeight >= 0.001f && LastLookDirection.SizeSquared() >= KINDA_SMALL_NUMBER)
	{
		// 목표 방향을 머리의 부모(목) 공간으로 옮겨, 보정된 머리 회전 위에 덧붙인다
		const FVector Desired = ParentInverse.TransformVector(LastLookDirection).GetSafeNormal();
		const FVector Current = Local.Rotation.RotateVector(HeadLocalForward).GetSafeNormal();
		const FVector Axis = Current.Cross(Desired).GetSafeNormal();
		if (Axis.SizeSquared() >= KINDA_SMALL_NUMBER)
		{
			const float Angle = std::acos(FMath::Clamp(Current.Dot(Desired), -1.0f, 1.0f));
			const float Applied = FMath::Min(Angle, FMath::DegreesToRadians(MaxHeadAngle)) * LookWeight;
			Local.Rotation = (FQuat::MakeFromAxisAngle(Axis, Applied) * Local.Rotation).Normalized();
		}
	}
	SetBoneLocalTransform(HeadIndex, Local);
}

ACatActor::ACatActor()
{
	PrimaryActorTick.bCanEverTick = true;

	CatMesh = CreateDefaultSubobject<UCatMeshComponent>("CatMesh");
	SetRootComponent(CatMesh);
	PathFollower = CreateDefaultSubobject<UPathFollowingComponent>("PathFollower");

	if (FPaths::HasProject())
		ApplyDefaultAssets();
}

ACatActor::~ACatActor() = default;

void ACatActor::ApplyDefaultAssets()
{
	if (auto* Mesh = UAssetManager::GetAssetByPath<USkeletalMesh>(DefaultMeshPath))
		CatMesh->SetSkeletalMesh(Mesh);
	else
		KRS_LOG(Error, "Cat mesh could not be loaded: {}", DefaultMeshPath);

	if (UMaterial* Material = UAssetManager::Get().LoadMaterial(DefaultMaterialPath))
		CatMesh->SetMaterial(0, Material);

	if (UAnimSequence* Idle = UAssetManager::Get().LoadAnimSequence(DefaultIdlePath))
	{
		CatMesh->SetAnimation(Idle);
		if (UAnimSingleNodeInstance* Instance = CatMesh->GetSingleNodeInstance())
			Instance->SetLooping(true);
	}
}

void ACatActor::BeginPlay()
{
	Super::BeginPlay();

	if (!bFollowPlayer)
		return;

	BuildFollowAnimGraph();
	LoadWarpRuleScript();
	ResetFollowState();
	LastRepathCatLocation = GetActorLocation();
}

void ACatActor::BuildFollowAnimGraph()
{
	if (!CatMesh)
		return;

	AnimGraph = CatMesh->CreateAnimGraph();
	if (!AnimGraph)
		return;

	auto LoadSeqOrFallback = [this](const FString& Path, UAnimSequence* Fallback) -> UAnimSequence*
	{
		if (!Path.empty())
		{
			const FString Resolved = FAssetUtils::ResolveAssetFilePath(Path);
			std::error_code Ec;
			if (!Resolved.empty() && std::filesystem::exists(FPaths::FromUtf8(Resolved), Ec))
			{
				if (UAnimSequence* Seq = AnimGraph->LoadSequence(Path))
					return Seq;
			}
		}
		return Fallback;
	};

	UAnimSequence* IdleSeq = LoadSeqOrFallback(DefaultIdlePath, nullptr);
	UAnimSequence* WalkSeq = LoadSeqOrFallback(WalkAnimationPath, IdleSeq);
	UAnimSequence* SitDownSeq = LoadSeqOrFallback(SitDownAnimationPath, IdleSeq);
	UAnimSequence* SitIdleSeq = LoadSeqOrFallback(SitIdleAnimationPath, IdleSeq);
	UAnimSequence* StandUpSeq = LoadSeqOrFallback(StandUpAnimationPath, IdleSeq);

	bHasWalkAnimation = (WalkSeq != nullptr && WalkSeq != IdleSeq);
	const float InitialWalkPlayRate = ComputeWalkPlayRate(FollowSpeed);

	const int32 IdleNode = AnimGraph->AddSequencePlayer(IdleSeq, true);
	WalkPlayerNode = AnimGraph->AddSequencePlayer(WalkSeq, true, InitialWalkPlayRate);
	const int32 WalkNode = WalkPlayerNode;
	const int32 SitDownNode = AnimGraph->AddSequencePlayer(SitDownSeq, false);
	const int32 SitIdleNode = AnimGraph->AddSequencePlayer(SitIdleSeq, true);
	const int32 StandUpNode = AnimGraph->AddSequencePlayer(StandUpSeq, false);

	StateMachineNode = AnimGraph->AddStateMachine();
	const int32 IdleState = AnimGraph->AddState(StateMachineNode, FName("Idle"), IdleNode);
	const int32 WalkState = AnimGraph->AddState(StateMachineNode, FName("Walk"), WalkNode);
	const int32 SitDownState = AnimGraph->AddState(StateMachineNode, FName("SitDown"), SitDownNode);
	const int32 SitIdleState = AnimGraph->AddState(StateMachineNode, FName("SitIdle"), SitIdleNode);
	const int32 StandUpState = AnimGraph->AddState(StateMachineNode, FName("StandUp"), StandUpNode);

	AnimGraph->SetBool("WantsMove", false);
	AnimGraph->SetBool("WantsSit", false);

	constexpr float FadeDuration = 0.2f;
	UAnimGraphInstance* Graph = AnimGraph;

	AnimGraph->AddTransition(StateMachineNode, IdleState, WalkState,
		AnimGraph->MakeBoolRule("WantsMove", true), FadeDuration, 0);
	AnimGraph->AddTransition(StateMachineNode, IdleState, SitDownState,
		AnimGraph->MakeBoolRule("WantsSit", true), FadeDuration, 1);
	AnimGraph->AddTransition(StateMachineNode, WalkState, IdleState,
		AnimGraph->MakeBoolRule("WantsMove", false), FadeDuration, 0);

	AnimGraph->AddTransition(StateMachineNode, SitDownState, StandUpState,
		AnimGraph->MakeBoolRule("WantsMove", true), FadeDuration, 0);
	AnimGraph->AddTransition(StateMachineNode, SitDownState, IdleState,
		[Graph](const FAnimTransitionContext&)
		{
			return !Graph->GetBool("WantsMove") && !Graph->GetBool("WantsSit");
		},
		FadeDuration, 1);
	AnimGraph->AddTransition(StateMachineNode, SitDownState, SitIdleState,
		AnimGraph->MakeFinishedRule(SitDownNode), FadeDuration, 2);

	AnimGraph->AddTransition(StateMachineNode, SitIdleState, StandUpState,
		AnimGraph->MakeBoolRule("WantsMove", true), FadeDuration, 0);
	AnimGraph->AddTransition(StateMachineNode, SitIdleState, IdleState,
		[Graph](const FAnimTransitionContext&)
		{
			return !Graph->GetBool("WantsMove") && !Graph->GetBool("WantsSit");
		},
		FadeDuration, 1);

	AnimGraph->AddTransition(StateMachineNode, StandUpState, IdleState,
		[Graph, StandUpNode](const FAnimTransitionContext&)
		{
			const auto* Player = Graph->GetNode<FAnimNode_SequencePlayer>(StandUpNode);
			return !Graph->GetBool("WantsMove") && Player && Player->IsFinished();
		},
		FadeDuration, 0);
	AnimGraph->AddTransition(StateMachineNode, StandUpState, WalkState,
		AnimGraph->MakeFinishedRule(StandUpNode), FadeDuration, 1);

	AnimGraph->SetInitialState(StateMachineNode, IdleState);
	AnimGraph->SetRoot(StateMachineNode);
}

void ACatActor::LoadWarpRuleScript()
{
	if (WarpRuleScriptPath.empty())
		return;

	const FString NormalizedPath = FLuaScriptManager::NormalizeScriptPath(WarpRuleScriptPath);
	WarpRuleScript = MakeUnique<FLuaScriptInstance>();
	if (!WarpRuleScript->Load(this, NormalizedPath))
		KRS_LOG(Warning, "[CatActor] Failed to load warp rule script: {}", NormalizedPath);
}

void ACatActor::ResetFollowState()
{
	if (PathFollower)
		PathFollower->Reset();

	bIsFollowingPlayer = false;
	RepathTimer = 0.0f;
	IdleSitTimer = 0.0f;
	UnreachableTimer = 0.0f;
	BlockedRetryTimer = 0.0f;
	LastPathStatus = "Idle";

	if (AnimGraph)
	{
		AnimGraph->SetBool("WantsMove", false);
		AnimGraph->SetBool("WantsSit", false);
	}
}

float ACatActor::ComputeWalkPlayRate(float CurrentSpeed) const
{
	if (!bHasWalkAnimation || WalkCycleBaseSpeed <= KINDA_SMALL_NUMBER)
		return 1.0f;

	const float Scale = FMath::Max(WalkPlayRateScale, 0.1f);
	return FMath::Clamp((CurrentSpeed / WalkCycleBaseSpeed) * Scale, 0.5f, 4.0f);
}

float ACatActor::ResolveGroundZ(const FVector& Location, float FallbackZ, AActor* PlayerPawn) const
{
	UWorld* World = GetWorld();
	if (!World)
		return FallbackZ + GroundOffsetZ;

	FCollisionQueryParams QueryParams(this);
	QueryParams.AddIgnoredActor(PlayerPawn);

	const float TraceTop = FMath::Max(Location.Z, FallbackZ) + FMath::Max(AgentHeight, 40.0f);
	const float TraceBottom = FMath::Min(Location.Z, FallbackZ) - 120.0f;

	FHitResult GroundHit;
	if (World->LineTraceSingleByChannel(
			GroundHit,
			FVector(Location.X, Location.Y, TraceTop),
			FVector(Location.X, Location.Y, TraceBottom),
			ECC_Pawn,
			QueryParams) &&
		GroundHit.bBlockingHit)
	{
		return GroundHit.ImpactPoint.Z + GroundOffsetZ;
	}

	return FallbackZ + GroundOffsetZ;
}

bool ACatActor::TryWarpToTarget(const FVector& WarpTarget, const FVector& PlayerLocation, AActor* PlayerPawn)
{
	if (!CatMesh)
		return false;

	FVector FinalLocation = WarpTarget;
	FinalLocation.Z = ResolveGroundZ(WarpTarget, WarpTarget.Z, PlayerPawn);

	FRotator FinalRotation = GetActorRotation();
	const FVector ToPlayer(PlayerLocation.X - FinalLocation.X, PlayerLocation.Y - FinalLocation.Y, 0.0f);
	if (ToPlayer.SizeSquared() >= KINDA_SMALL_NUMBER)
	{
		const float DesiredWorldYaw = FMath::RadiansToDegrees(std::atan2(ToPlayer.Y, ToPlayer.X));
		FinalRotation.Yaw = FMath::UnwindDegrees(DesiredWorldYaw - CatMesh->GetMeshForwardYawOffsetDegrees());
	}

	CatMesh->SetWorldLocationAndRotation(FinalLocation, FinalRotation, false);
	ResetFollowState();
	LastRepathCatLocation = FinalLocation;
	return true;
}

void ACatActor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	UWorld* World = GetWorld();
	if (!World || !World->IsGameWorld() || !World->HasBegunPlay() || World->IsPaused() || !bFollowPlayer)
		return;

	if (WarpRuleScript)
		WarpRuleScript->UpdateHotReload(DeltaTime);

	if (!CatMesh || !PathFollower)
		return;

	APawn* PlayerPawn = World->GetPlayerPawn();
	if (!PlayerPawn)
		return;

	const auto* PhotoPC = Cast<APhotoPuzzlePlayerController>(World->GetPlayerController());
	if (PhotoPC && PhotoPC->IsRewinding())
	{
		if (AnimGraph)
			AnimGraph->SetBool("WantsMove", false);
		return;
	}

	const float SafeDeltaTime = FMath::Clamp(DeltaTime, 0.0f, 0.1f);
	const FVector CatLocation = GetActorLocation();
	const FVector PlayerLocation = PlayerPawn->GetActorLocation();
	const float Distance3D = FVector::Distance(CatLocation, PlayerLocation);
	const float Distance2D = FVector(PlayerLocation.X - CatLocation.X, PlayerLocation.Y - CatLocation.Y, 0.0f).Size();
	const float EffectiveDistance = (std::abs(PlayerLocation.Z - CatLocation.Z) <= 140.0f) ? Distance2D : Distance3D;
	const float EffectiveStopDist = FMath::Min(StopFollowDistance, StartFollowDistance);

	if (!bIsFollowingPlayer)
	{
		if (EffectiveDistance >= StartFollowDistance)
		{
			bIsFollowingPlayer = true;
			IdleSitTimer = 0.0f;
			RepathTimer = RepathInterval;
		}
	}
	else if (EffectiveDistance <= EffectiveStopDist)
	{
		bIsFollowingPlayer = false;
		PathFollower->Reset();
		LastPathStatus = "Idle";
		UnreachableTimer = 0.0f;
		BlockedRetryTimer = 0.0f;
	}

	const bool bInWalkState = AnimGraph && StateMachineNode != INDEX_NONE &&
		(AnimGraph->GetCurrentStateName(StateMachineNode) == FName("Walk"));

	if (bIsFollowingPlayer)
	{
		RepathTimer += SafeDeltaTime;
		if (LastPathStatus == "Blocked")
			BlockedRetryTimer += SafeDeltaTime;

		const bool bShouldRepath = RepathTimer >= RepathInterval &&
			(LastPathStatus != "Blocked" || BlockedRetryTimer >= 1.5f);

		if (bShouldRepath)
		{
			RepathTimer = 0.0f;
			BlockedRetryTimer = 0.0f;

			UNavigationSystemV1* NavSys = UNavigationSystemV1::GetCurrent(World);
			if (!NavSys || !NavSys->IsNavigationBuilt())
			{
				PathFollower->Reset();
				LastPathStatus = "NoPath";
			}
			else
			{
				FVector GoalLocation = PlayerLocation;
				if (const auto* Character = Cast<ACharacter>(PlayerPawn); Character && Character->CapsuleComponent)
					GoalLocation.Z -= Character->CapsuleComponent->GetScaledCapsuleHalfHeight();

				FNavAgentProperties CatAgent;
				CatAgent.Radius = AgentRadius;
				CatAgent.Height = AgentHeight;
				const FNavQueryExtent GoalExtent{100.0f, 140.0f};
				const FNavigationPathResult PathResult = NavSys->FindPathToLocationSynchronously(
					CatLocation, GoalLocation, CatAgent, &GoalExtent);

				if (PathResult.Status == ENavigationQueryResult::Success ||
					PathResult.Status == ENavigationQueryResult::PartialPath)
				{
					const bool bPartial = (PathResult.Status == ENavigationQueryResult::PartialPath);
					const float MovedSinceLastRepath = FVector::Distance(CatLocation, LastRepathCatLocation);
					const bool bCanUpdatePath = !bInWalkState || !PathFollower->IsFollowing() || MovedSinceLastRepath >= 5.0f;

					if (bCanUpdatePath)
					{
						if (PathFollower->SetPath(PathResult.PathPoints, WaypointAcceptanceRadius, bPartial, WaypointVerticalAcceptance))
						{
							LastPathStatus = bPartial ? "PartialPath" : "Success";
							LastRepathCatLocation = CatLocation;
						}
						else
						{
							PathFollower->Reset();
							LastPathStatus = "NoPath";
						}
					}
				}
				else
				{
					PathFollower->Reset();
					LastPathStatus = "NoPath";
				}
			}
		}
	}

	float AppliedWalkSpeed = FollowSpeed;

	if (bIsFollowingPlayer && PathFollower->IsFollowing() && bInWalkState)
	{
		FVector Waypoint = CatLocation;
		const bool bHasWaypoint = PathFollower->GetCurrentWaypoint(Waypoint);
		const FVector MoveDir = PathFollower->Update(CatLocation, SafeDeltaTime);
		const ENavigationPathFollowStatus FollowStatus = PathFollower->GetStatus();

		if (FollowStatus == ENavigationPathFollowStatus::Following)
		{
			FVector NewLocation = CatLocation;
			if (MoveDir.SizeSquared() > KINDA_SMALL_NUMBER)
			{
				const float DeltaX = MoveDir.X * FollowSpeed * SafeDeltaTime;
				const float DeltaY = MoveDir.Y * FollowSpeed * SafeDeltaTime;
				NewLocation.X += DeltaX;
				NewLocation.Y += DeltaY;
				if (SafeDeltaTime > KINDA_SMALL_NUMBER)
					AppliedWalkSpeed = std::sqrt(DeltaX * DeltaX + DeltaY * DeltaY) / SafeDeltaTime;
			}

			const float FallbackZ = bHasWaypoint ? Waypoint.Z : CatLocation.Z;
			const float TargetZ = ResolveGroundZ(NewLocation, FallbackZ, PlayerPawn);
			NewLocation.Z = FMath::FInterpTo(CatLocation.Z, TargetZ, SafeDeltaTime, 12.0f);

			FRotator NewRotation = GetActorRotation();
			if (MoveDir.SizeSquared() > KINDA_SMALL_NUMBER)
			{
				const float DesiredWorldYaw = FMath::RadiansToDegrees(std::atan2(MoveDir.Y, MoveDir.X));
				const float TargetActorYaw = FMath::UnwindDegrees(DesiredWorldYaw - CatMesh->GetMeshForwardYawOffsetDegrees());
				NewRotation = FMath::RInterpTo(
					NewRotation,
					FRotator(NewRotation.Pitch, TargetActorYaw, NewRotation.Roll),
					SafeDeltaTime,
					RotationSpeed);
			}

			CatMesh->SetWorldLocationAndRotation(NewLocation, NewRotation, false);
		}
		else if (FollowStatus == ENavigationPathFollowStatus::Reached)
		{
			bIsFollowingPlayer = false;
			LastPathStatus = "Idle";
			UnreachableTimer = 0.0f;
		}
		else if (FollowStatus == ENavigationPathFollowStatus::ReachedPartialEnd)
		{
			LastPathStatus = "NoPath";
		}
		else if (FollowStatus == ENavigationPathFollowStatus::Blocked)
		{
			LastPathStatus = "Blocked";
			BlockedRetryTimer = 0.0f;
		}
	}

	const bool bShouldMove = bIsFollowingPlayer && PathFollower->IsFollowing();
	if (bShouldMove)
		IdleSitTimer = 0.0f;
	else
		IdleSitTimer += SafeDeltaTime;

	if (AnimGraph)
	{
		if (bHasWalkAnimation && WalkPlayerNode != INDEX_NONE)
		{
			if (auto* WalkPlayer = AnimGraph->GetNode<FAnimNode_SequencePlayer>(WalkPlayerNode))
				WalkPlayer->PlayRate = ComputeWalkPlayRate(AppliedWalkSpeed);
		}
		AnimGraph->SetBool("WantsMove", bShouldMove);
		AnimGraph->SetBool("WantsSit", !bShouldMove && IdleSitTimer >= SitDelay);
	}

	if (bIsFollowingPlayer && (LastPathStatus == "NoPath" || LastPathStatus == "Blocked"))
	{
		UnreachableTimer += SafeDeltaTime;
		if (WarpRuleScript)
		{
			FVector PlayerEyeLocation = PlayerLocation;
			FVector PlayerForward = PlayerPawn->GetActorQuat().GetForwardVector();
			if (const auto* Character = Cast<APhotoPuzzleCharacter>(PlayerPawn))
			{
				if (const UCameraComponent* Eye = Character->GetEyeCamera())
				{
					PlayerEyeLocation = Eye->GetWorldLocation();
					PlayerForward = Eye->GetWorldRotation().Quaternion().GetForwardVector();
				}
			}

			FLuaWarpRuleContext Ctx;
			Ctx.CatLocation = GetActorLocation();
			Ctx.PlayerLocation = PlayerLocation;
			Ctx.PlayerEyeLocation = PlayerEyeLocation;
			Ctx.PlayerForward = PlayerForward;
			Ctx.Distance = Distance3D;
			Ctx.PathStatus = LastPathStatus;
			Ctx.UnreachableDuration = UnreachableTimer;
			Ctx.bIsRewinding = false;
			Ctx.AgentRadius = AgentRadius;
			Ctx.AgentHeight = AgentHeight;
			Ctx.WarpDistance = WarpDistance;
			Ctx.WarpDelay = WarpDelay;

			FVector WarpTarget = FVector::ZeroVector;
			if (WarpRuleScript->EvaluateWarpRule("EvaluateWarp", Ctx, WarpTarget))
				TryWarpToTarget(WarpTarget, PlayerLocation, PlayerPawn);
		}
	}
	else
	{
		UnreachableTimer = 0.0f;
	}
}
