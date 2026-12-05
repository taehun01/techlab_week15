#include "EnginePCH.h"
#include "CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Character.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Collision/CollisionTypes.h"
#include "Collision/HitResult.h"
#include "Engine/World.h"
#include "UObject/Casts.h"
#include <algorithm>
#include <cmath>

namespace
{
	constexpr float FloorProbeRadiusScale = 0.9f;
}

UCharacterMovementComponent::UCharacterMovementComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	Velocity = FVector::ZeroVector;
}

void UCharacterMovementComponent::InitializeComponent()
{
	Super::InitializeComponent();
}

void UCharacterMovementComponent::TickComponent(float DeltaTime)
{
	Super::TickComponent(DeltaTime);
	if (!PawnOwner || !UpdatedComponent || DeltaTime <= 0.0f)
		return;

	const FVector InputVector = ConsumeInputVector();
	ControlledCharacterMove(InputVector, DeltaTime);
}

void UCharacterMovementComponent::ControlledCharacterMove(const FVector& InputVector, float DeltaTime)
{
	Acceleration = ScaleInputAcceleration(ConstrainInputAcceleration(InputVector));
	PerformMovement(DeltaTime);
}

FVector UCharacterMovementComponent::ConstrainInputAcceleration(const FVector& InputAcceleration) const
{
	return FVector(InputAcceleration.X, InputAcceleration.Y, 0.0f);
}

FVector UCharacterMovementComponent::ScaleInputAcceleration(const FVector& InputAcceleration) const
{
	return InputAcceleration.GetClampedToMaxSize(1.0f) * MaxAcceleration;
}

void UCharacterMovementComponent::PerformMovement(float DeltaTime)
{
	if (MovementMode == ECharacterMovementMode::Falling)
	{
		DiscardRootMotion();
		PhysFalling(DeltaTime);
		PhysicsRotation(DeltaTime);
		UpdateComponentVelocity();
		return;
	}

	// 루트 모션은 회전까지 직접 정하므로 PhysicsRotation을 하지 않는다
	const bool bRootMotion = ApplyRootMotion(DeltaTime);
	if (!bRootMotion)
		PhysWalking(DeltaTime);

	MaintainFloor();

	if (!bRootMotion)
		PhysicsRotation(DeltaTime);
	UpdateComponentVelocity();
}

void UCharacterMovementComponent::PhysWalking(float DeltaTime)
{
	CalcVelocity(DeltaTime, GroundFriction, BrakingDecelerationWalking);
	Velocity.Z = 0.0f;

	const FVector Delta = Velocity * DeltaTime;
	if (Delta.SizeSquared() > SMALL_NUMBER)
		SafeMoveWithSlide(Delta, UpdatedComponent->GetWorldRotation());
}

void UCharacterMovementComponent::PhysFalling(float DeltaTime)
{
	// 수평: 입력은 AirControl 비율만 쓰고, 마찰·제동은 없다 (UE FallingLateralFriction/BrakingDecelerationFalling = 0)
	const float VerticalSpeed = Velocity.Z;
	Velocity.Z = 0.0f;
	const FVector InputAcceleration = Acceleration;
	Acceleration = InputAcceleration * AirControl;
	CalcVelocity(DeltaTime, 0.0f, 0.0f);
	Acceleration = InputAcceleration; // 회전(bOrientRotationToMovement)은 원래 입력 방향을 쓴다

	const FRotator Rotation = UpdatedComponent->GetWorldRotation();
	const FVector Horizontal = Velocity * DeltaTime;
	if (Horizontal.SizeSquared() > SMALL_NUMBER)
		SafeMoveWithSlide(Horizontal, Rotation); // 벽에 막히면 미끄러진다 (Velocity.Z는 아직 0)

	// 수직: 중력 적분 (사다리꼴)
	const float GravityZ = -Gravity * GravityScale; // 월드 단위 cm/s²
	const float NewVerticalSpeed = std::max(VerticalSpeed + GravityZ * DeltaTime, -TerminalVelocity);
	const float DeltaZ = 0.5f * (VerticalSpeed + NewVerticalSpeed) * DeltaTime;
	Velocity.Z = NewVerticalSpeed;

	if (DeltaZ > 0.0f)
	{
		// 올라가는 중: 천장에 막히면 SafeMoveWithSlide가 위쪽 속도를 없앤다
		SafeMoveWithSlide(FVector(0.0f, 0.0f, DeltaZ), Rotation);
		return;
	}

	// 하강 스윕에서 먼저 닿는 면까지 이동하고, 걸을 수 있는 접촉에서만 착지
	const FVector FallDelta(0.0f, 0.0f, DeltaZ);
	FHitResult Hit(1.0f);
	if (MoveUpdatedComponent(FallDelta, Rotation, true, &Hit))
	{
		return;
	}

	if (IsWalkable(Hit))
	{
		ProcessLanded(Hit);
		return;
	}

	// 하강을 시작한 자리에서 막혔지만 관통 깊이가 거의 0이면, 발밑 접촉인지 별도로 확인
	if (Hit.bStartPenetrating && Hit.PenetrationDepth <= KINDA_SMALL_NUMBER)
	{
		// 밀어내기 방향이 위쪽이면 바닥 후보. PhysX가 방향을 주지 않은 경우에도 발밑 검사 허용
		// 옆이나 아래를 향하는 방향이 명확하면 벽·천장 접촉이므로 착지 후보에서 제외
		const bool bHasNoNormal = Hit.Normal.SizeSquared() <= SMALL_NUMBER;
		if (bHasNoNormal || Hit.Normal.Z > KINDA_SMALL_NUMBER)
		{
			// 발 위아래 0.3cm 안에서 걸을 수 있는 바닥을 찾은 경우에만 해당 바닥 히트로 착지
			constexpr float MaxLandingContactDist = 0.3f;
			FHitResult Support;
			if (FindFloor(MaxLandingContactDist, Support))
			{
				const float FloorDist = Support.Distance - GetCapsuleHalfHeight();
				if (std::abs(FloorDist) <= MaxLandingContactDist)
				{
					ProcessLanded(Support);
					return;
				}
			}
		}
	}

	// 보행 불가 면에 막히면 충돌 법선 방향 성분만 제거하고, 경사/모서리를 따라 미끄러지도록 속도 유지
	const FVector ImpactNormal = Hit.ImpactNormal.GetSafeNormal();
	if (ImpactNormal.SizeSquared() > SMALL_NUMBER)
	{
		const float VDotN = Velocity.Dot(ImpactNormal);
		if (VDotN < 0.0f)
		{
			Velocity = Velocity - ImpactNormal * VDotN;
		}
		Velocity.Z = std::min(Velocity.Z, 0.0f);
	}
	else
	{
		Velocity.Z = 0.0f;
	}

	// 시작 관통이 없으면 남은 하강량을 내리막 방향으로 다시 스윕하고, 보행 가능한 면에 닿으면 착지
	if (!Hit.bStartPenetrating && ImpactNormal.SizeSquared() > SMALL_NUMBER)
	{
		FVector Slide = ComputeSlideVector(FallDelta, 1.0f - Hit.Time, ImpactNormal, Hit);

		// 수직 벽이나 메시 옆모서리에 걸려 수평 탈출 성분이 거의 없으면, 법선의 수평 방향으로 최소 거리만큼 밀어낸다
		const FVector HorizNormal(ImpactNormal.X, ImpactNormal.Y, 0.0f);
		if (HorizNormal.SizeSquared() > SMALL_NUMBER)
		{
			const float HorizSlideSq = Slide.X * Slide.X + Slide.Y * Slide.Y;
			constexpr float MinLedgePushOut = 0.2f;
			if (HorizSlideSq < MinLedgePushOut * MinLedgePushOut)
			{
				Slide += HorizNormal.GetSafeNormal() * MinLedgePushOut;
			}
		}

		if (Slide.Z < -KINDA_SMALL_NUMBER || Slide.SizeSquared() > SMALL_NUMBER)
		{
			FHitResult SlideHit(1.0f);
			if (!MoveUpdatedComponent(Slide, Rotation, true, &SlideHit))
			{
				if (IsWalkable(SlideHit))
				{
					ProcessLanded(SlideHit);
				}
				else if (SlideHit.ImpactNormal.SizeSquared() > SMALL_NUMBER)
				{
					const FVector SlideNormal = SlideHit.ImpactNormal.GetSafeNormal();
					const float SlideVDotN = Velocity.Dot(SlideNormal);
					if (SlideVDotN < 0.0f)
					{
						Velocity = Velocity - SlideNormal * SlideVDotN;
					}
					Velocity.Z = std::min(Velocity.Z, 0.0f);
				}
			}
		}
	}
}

void UCharacterMovementComponent::MaintainFloor()
{
	if (!CanUseFloor())
		return;

	FHitResult Floor;
	// 발밑 간격이 0.6~1.0cm면 현재 높이를 유지하고, 범위를 벗어날 때만 중간값인 0.8cm로 보정
	constexpr float MinFloorDist = 0.6f;
	constexpr float MaxFloorDist = 1.0f;
	constexpr float TargetFloorDist = (MinFloorDist + MaxFloorDist) * 0.5f;

	if (FindFloor(MaxStepHeight + MaxFloorDist, Floor))
	{
		// 중심~바닥 거리에서 캡슐 반높이를 빼 발밑 간격 계산
		const float HalfHeight = GetCapsuleHalfHeight();
		const float FloorDist = Floor.Distance - HalfHeight;

		if (FloorDist >= MinFloorDist && FloorDist <= MaxFloorDist)
		{
			return;
		}
		const FRotator Rotation = UpdatedComponent->GetWorldRotation();
		const float AdjustZ = TargetFloorDist - FloorDist;
		if (AdjustZ > 0.0f)
		{
			// 바닥에 너무 가까우면 한 번에 최대 0.8cm만 상승. 머리 위 장애물은 캡슐 스윕으로 검사
			// 낮은 천장에 막혀 목표 간격을 만들지 못해도, 발밑에서 이미 찾은 바닥을 기준으로 보행 유지
			const float Raise = std::min(AdjustZ, TargetFloorDist);
			MoveUpdatedComponent(FVector(0.0f, 0.0f, Raise), Rotation, true, nullptr);
			return;
		}

		// 바닥이 멀어졌으면 목표 간격까지만 하강. 끝까지 이동했거나 도중에 걸을 수 있는 면을 만나면 보행 유지
		FHitResult Support(1.0f);
		if (MoveUpdatedComponent(FVector(0.0f, 0.0f, AdjustZ), Rotation, true, &Support) || IsWalkable(Support))
		{
			return;
		}

		// 캡슐 옆면이 급경사에 먼저 막힌 경우, 발 중앙 바로 아래에 평지가 있는지 레이로 재검사
		// 레이는 발 위 0.3cm에서 발 아래 최대 보행 간격까지만 검사하여 절벽 아래의 먼 바닥 제외
		if (Support.bBlockingHit && !Support.bStartPenetrating)
		{
			constexpr float FloorContactTolerance = 0.3f;
			const FVector Feet = UpdatedComponent->GetWorldLocation() - FVector(0.0f, 0.0f, HalfHeight);
			const FVector Start = Feet + FVector(0.0f, 0.0f, FloorContactTolerance);
			const FVector End = Feet - FVector(0.0f, 0.0f, MaxFloorDist);
			const AActor* Owner = GetOwner();
			const FCollisionQueryParams Params(Owner);
			FHitResult Ground(1.0f);
			if (Owner->GetWorld()->LineTraceSingleByChannel(Ground, Start, End, ECC_Pawn, Params) && IsWalkable(Ground))
			{
				return;
			}
		}
	}

	// 발밑에 바닥이 없다 (절벽 끝): 떨어진다
	if (GravityScale > 0.0f)
	{
		Velocity.Z = 0.0f;
		SetMovementMode(ECharacterMovementMode::Falling);
	}
}

bool UCharacterMovementComponent::FindFloor(float ExtraDistance, FHitResult& OutHit) const
{
	if (!CanUseFloor())
		return false;

	const AActor* Owner = GetOwner();
	const UWorld* World = Owner->GetWorld();
	const FVector Start = UpdatedComponent->GetWorldLocation();
	const float HalfHeight = GetCapsuleHalfHeight();
	const float Extra = std::max(ExtraDistance, 0.0f);
	const FVector Down(0.0f, 0.0f, -1.0f);

	// 캡슐 중심에서 캡슐보다 조금 가는 구를 아래로 쓸어 본다. 중심 레이 하나로는 캡슐 아래 반구가 걸친
	// 계단 모서리를 못 보고 그 아래 바닥을 찾는다 (StepUp으로 올라선 직후 다시 끌어내려진다).
	// 벽 옆에 붙어 서 있을 때 벽에 걸리지 않게 반지름을 줄인다
	const float Radius = GetCapsuleRadius() * FloorProbeRadiusScale;

	// 자기 캡슐과 시작부터 겹친 형상을 바닥 후보에서 제외
	FCollisionQueryParams Params(Owner);
	Params.bFindInitialOverlaps = false;

	FHitResult Hit(1.0f);
	if (Radius > KINDA_SMALL_NUMBER && Radius < HalfHeight)
	{
		const float TraceLength = HalfHeight - Radius + Extra; // 구 바닥이 발 아래 Extra까지 내려간다
		const FVector SweepEnd = Start + Down * TraceLength;

		if (World->SweepSingleByChannel(Hit, Start, SweepEnd, FQuat::Identity(), ECC_Pawn, FCollisionShape::MakeSphere(Radius), Params) 
			&& IsWalkable(Hit))
		{
			// 구 중심 이동 거리에 반지름을 더해 레이와 같은 중심~바닥 거리로 보정
			Hit.Distance += Radius;

			// 경사에서는 실제 캡슐이 작은 검사 구보다 먼저 지면에 접촉
			// 보행 중에는 두 반지름의 차이로 생긴 수직 거리만 차감
			if (IsMovingOnGround())
			{
				const float RadiusDifference = GetCapsuleRadius() - Radius;
				const float FloorNormalZ = Hit.ImpactNormal.Z;
				Hit.Distance -= RadiusDifference * (1.0f / FloorNormalZ - 1.0f);
			}

			OutHit = Hit;
			return true;
		}
	}

	// 구 스윕에서 유효한 바닥을 찾지 못했을 때 캡슐 중심 아래 표면을 레이로 재검사
	// 레이는 중심에서 표면까지 직접 잰 거리이므로 반지름 보정 생략
	const FVector TraceEnd = Start + Down * (HalfHeight + Extra);
	if (World->LineTraceSingleByChannel(Hit, Start, TraceEnd, ECC_Pawn, Params) && IsWalkable(Hit))
	{
		OutHit = Hit;
		return true;
	}

	return false;
}

bool UCharacterMovementComponent::IsWalkable(const FHitResult& Hit) const
{
	// 시작 겹침의 탈출 방향과 수직 벽을 바닥 판정에서 제외
	if (!Hit.bBlockingHit || Hit.bStartPenetrating || Hit.ImpactNormal.Z <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	// 각도를 Z-up 단위 법선의 최소 Z값으로 변환
	const float Angle = std::clamp(WalkableFloorAngle, 0.0f, 90.0f);
	return Hit.ImpactNormal.Z + KINDA_SMALL_NUMBER >= std::cos(FMath::DegreesToRadians(Angle));
}

float UCharacterMovementComponent::GetCapsuleRadius() const
{
	if (const UCapsuleComponent* Capsule = Cast<UCapsuleComponent>(UpdatedComponent))
		return Capsule->GetScaledCapsuleRadius();
	return 0.0f;
}

float UCharacterMovementComponent::GetCapsuleHalfHeight() const
{
	if (const UCapsuleComponent* Capsule = Cast<UCapsuleComponent>(UpdatedComponent))
		return Capsule->GetScaledCapsuleHalfHeight();
	return UpdatedComponent ? UpdatedComponent->GetCollisionRadius() : 0.0f;
}

bool UCharacterMovementComponent::CanUseFloor() const
{
	const AActor* Owner = GetOwner();
	return UpdatedComponent && Owner && Owner->GetActorEnableCollision() && Owner->GetWorld();
}

void UCharacterMovementComponent::SetMovementMode(ECharacterMovementMode NewMode)
{
	MovementMode = NewMode;
}

bool UCharacterMovementComponent::DoJump()
{
	if (!IsMovingOnGround() || !CanUseFloor() || JumpZVelocity <= 0.0f)
		return false;

	Velocity.Z = JumpZVelocity;
	SetMovementMode(ECharacterMovementMode::Falling);
	return true;
}

void UCharacterMovementComponent::ProcessLanded(const FHitResult& Hit)
{
	Velocity.Z = 0.0f;
	SetMovementMode(ECharacterMovementMode::Walking);

	if (ACharacter* Character = Cast<ACharacter>(PawnOwner))
		Character->Landed(Hit);
}

void UCharacterMovementComponent::DiscardRootMotion()
{
	const ACharacter* Character = Cast<ACharacter>(PawnOwner);
	USkeletalMeshComponent* Mesh = Character ? Character->SkeletalMeshComponent : nullptr;
	if (Mesh && Mesh->HasPendingRootMotion())
		Mesh->ConsumeRootMotion();
}

bool UCharacterMovementComponent::ApplyRootMotion(float DeltaTime)
{
	const ACharacter* Character = Cast<ACharacter>(PawnOwner);
	USkeletalMeshComponent* Mesh = Character ? Character->SkeletalMeshComponent : nullptr;
	if (!Mesh || !Mesh->HasPendingRootMotion())
	{
		return false;
	}

	// 월드 공간 delta. 걷기 중이므로 UE처럼 수직 이동은 버린다
	const FTransform Delta = Mesh->ConsumeRootMotion();
	const FVector Move(Delta.Location.X, Delta.Location.Y, 0.0f);
	Velocity = Move * (1.0f / DeltaTime); // 애니메이션 등에서 속도를 읽을 수 있게 남긴다

	// Root Motion의 전체 회전을 현재 회전 앞에 곱해 누적한다 (Pitch, Yaw, Roll).
	const FQuat NewQuat = (Delta.Rotation * FQuat(UpdatedComponent->GetWorldRotation())).Normalized();
	const FRotator NewRotation = NewQuat.ToFRotator();

	if (Move.SizeSquared() > SMALL_NUMBER)
		SafeMoveWithSlide(Move, NewRotation); // Sweep: 벽에 막힌다. 낮은 턱은 MaintainFloor가 올려 준다
	else
		MoveUpdatedComponent(FVector::ZeroVector, NewRotation, false, nullptr);

	UpdateComponentVelocity();
	return true;
}

namespace
{
	// UE FMath::FixedTurn: Current에서 Desired로 최단 방향으로 최대 DeltaRate도까지만 돈다
	float FixedTurn(float Current, float Desired, float DeltaRate)
	{
		if (DeltaRate <= 0.0f)
			return Current;
		const float Delta = FMath::UnwindDegrees(Desired - Current);
		if (std::abs(Delta) <= DeltaRate)
			return Desired;
		return FMath::NormalizeAxis(Current + (Delta > 0.0f ? DeltaRate : -DeltaRate));
	}
}

void UCharacterMovementComponent::PhysicsRotation(float DeltaTime)
{
	if (!bOrientRotationToMovement || !UpdatedComponent)
		return;

	const FRotator CurrentRotation = UpdatedComponent->GetWorldRotation();
	const FRotator DesiredRotation = ComputeOrientToMovementRotation(CurrentRotation);

	// 캐릭터는 수직을 유지한다 (UE ShouldRemainVertical): Pitch/Roll은 0, Yaw만 RotationRate로 돌린다
	FRotator NewRotation(0.0f, FixedTurn(CurrentRotation.Yaw, DesiredRotation.Yaw, RotationRate.Yaw * DeltaTime), 0.0f);
	if (std::abs(FMath::UnwindDegrees(NewRotation.Yaw - CurrentRotation.Yaw)) <= KINDA_SMALL_NUMBER &&
	    std::abs(CurrentRotation.Pitch) <= KINDA_SMALL_NUMBER && std::abs(CurrentRotation.Roll) <= KINDA_SMALL_NUMBER)
		return;

	// 위치는 그대로, 회전만 바꾼다
	MoveUpdatedComponent(FVector::ZeroVector, NewRotation, false, nullptr);
}

FRotator UCharacterMovementComponent::ComputeOrientToMovementRotation(const FRotator& CurrentRotation) const
{
	if (Acceleration.SizeSquared() < KINDA_SMALL_NUMBER * KINDA_SMALL_NUMBER)
		return CurrentRotation;

	FRotator Result;
	Result.LookDirection(Acceleration);
	return Result;
}

void UCharacterMovementComponent::CalcVelocity(float DeltaTime, float Friction, float BrakingDeceleration)
{
	if (Acceleration.SizeSquared() > SMALL_NUMBER)
	{
		// UE와 같이 가속 방향이 아닌 속도 성분을 Friction만큼 깎아 방향 전환을 빠르게 한다
		const float Speed = Velocity.Size();
		const FVector AccelDir = Acceleration.GetSafeNormal();
		Velocity = Velocity - (Velocity - AccelDir * Speed) * std::min(DeltaTime * Friction, 1.0f);
		Velocity = Velocity + Acceleration * DeltaTime;
		Velocity = Velocity.GetClampedToMaxSize(MaxWalkSpeed);
		return;
	}

	// 입력이 없으면 Friction 비율 감속 + 일정 감속. 0을 넘어 반대로 가지 않게 멈춘다
	const float Speed = Velocity.Size();
	if (Speed <= KINDA_SMALL_NUMBER)
	{
		Velocity = FVector::ZeroVector;
		return;
	}
	const float NewSpeed = std::max(Speed - (Speed * Friction + BrakingDeceleration) * DeltaTime, 0.0f);
	Velocity = Velocity * (NewSpeed / Speed);
}

bool UCharacterMovementComponent::MoveUpdatedComponent(const FVector& Delta, const FRotator& NewRotation, bool bSweep, FHitResult* Hit)
{
	const UCapsuleComponent* Capsule = Cast<UCapsuleComponent>(UpdatedComponent);
	const float Length = Delta.Size();
	// Sweep인 캡슐의 이동 검사일때만 이 함수 사용. 그외에는 부모 함수로 리턴
	if (!bSweep || !Capsule || !CanUseFloor() || Length <= KINDA_SMALL_NUMBER)
	{
		return Super::MoveUpdatedComponent(Delta, NewRotation, bSweep, Hit);
	}

	// 접촉 위치까지의 이동량에서 남길 여유 (cm)
	constexpr float ContactOffset = 0.1f;
	const AActor* Owner = GetOwner();
	const UWorld* World = Owner->GetWorld();
	const FCollisionQueryParams Params(Owner);

	// 표면에 딱 닿은 상태가 거리 0의 시작 겹침으로 잡히는 일을 줄이기 위한 검사 여유
	// 검사 도형의 반지름과 반높이에서 각각 최대 0.05cm 차감
	const float Radius = Capsule->GetScaledCapsuleRadius();
	const float QueryInset = std::min(0.05f, Radius * 0.1f);
	const FCollisionShape Shape = FCollisionShape::MakeCapsule(
		Radius - QueryInset, Capsule->GetScaledCapsuleHalfHeight() - QueryInset);

	FVector Start = Capsule->GetWorldLocation();
	FHitResult SweepHit(1.0f);
	bool bBlocked = World->SweepSingleByChannel(
	    SweepHit, Start, Start + Delta, FQuat::Identity(), ECC_Pawn, Shape, Params);

	// 시작 관통(또는 거리 0의 모서리 스침) 시 탈출 방향으로 보정하고 같은 이동을 재검사
	// 모서리처럼 두 면이 만나는 곳을 고려해 최대 3회까지 탈출을 시도한다
	constexpr int32 MaxDepenetrationIterations = 3;
	const FVector DeltaDir = Delta / Length;
	for (int32 Iter = 0; Iter < MaxDepenetrationIterations && bBlocked && SweepHit.bStartPenetrating; ++Iter)
	{
		const bool bHasValidNormal = SweepHit.ImpactNormal.SizeSquared() > SMALL_NUMBER;
		const FVector PushDir = bHasValidNormal ? SweepHit.ImpactNormal.GetSafeNormal() : -DeltaDir;

		if (SweepHit.PenetrationDepth > KINDA_SMALL_NUMBER)
		{
			const FVector Adjustment = PushDir * (SweepHit.PenetrationDepth + ContactOffset);
			Super::MoveUpdatedComponent(Adjustment, NewRotation, false, nullptr);
			Start = Capsule->GetWorldLocation();
			bBlocked = World->SweepSingleByChannel(
			    SweepHit, Start, Start + Delta, FQuat::Identity(), ECC_Pawn, Shape, Params);
			continue;
		}

		// 관통 깊이가 0인 스침 접촉(모서리/삼각형 경계 등):
		// 1) 이동 방향으로 ContactOffset만큼 전진한 위치가 겹치지 않으면 접촉면에서 멀어지는 이탈 이동으로 허용
		const FVector EscapeProbePos = Start + DeltaDir * ContactOffset;
		FHitResult ProbeHit(1.0f);
		if (!World->SweepSingleByChannel(
		        ProbeHit, EscapeProbePos, EscapeProbePos, FQuat::Identity(), ECC_Pawn, Shape, Params))
		{
			FCollisionQueryParams EscapeParams = Params;
			EscapeParams.bFindInitialOverlaps = false;
			bBlocked = World->SweepSingleByChannel(
			    SweepHit, Start, Start + Delta, FQuat::Identity(), ECC_Pawn, Shape, EscapeParams);
			break;
		}

		// 2) 이탈 이동이 아니면 PushDir로 ContactOffset만큼 물러나 시작 겹침이 해소되는지 확인
		const FVector CandidateStart = Start + PushDir * ContactOffset;
		FHitResult RetryHit(1.0f);
		const bool bRetryBlocked = World->SweepSingleByChannel(
		    RetryHit, CandidateStart, CandidateStart + Delta, FQuat::Identity(), ECC_Pawn, Shape, Params);
		if (!bRetryBlocked || !RetryHit.bStartPenetrating)
		{
			Super::MoveUpdatedComponent(PushDir * ContactOffset, NewRotation, false, nullptr);
			Start = Capsule->GetWorldLocation();
			SweepHit = RetryHit;
			bBlocked = bRetryBlocked;
		}
		break;
	}

	if (Hit)
	{
		*Hit = SweepHit;
	}

	// 급경사에서 접촉 노멀 방향으로 매 틱 밀면 높이가 누적될 수 있으므로 이동 방향으로 접촉 여유 확보
	// 충돌 거리에서 ContactOffset을 빼 접촉 직전까지만 이동
	const float Travel = bBlocked ? std::clamp(SweepHit.Distance - ContactOffset, 0.0f, Length) : Length;
	Super::MoveUpdatedComponent(Delta * (Travel / Length), NewRotation, false, nullptr);
	return !bBlocked;
}

void UCharacterMovementComponent::SafeMoveWithSlide(const FVector& Delta, const FRotator& NewRotation)
{
	// 첫 스윕에서 갈 수 있는 만큼 이동. 이동을 마쳤거나 관통 보정 뒤에도 시작 겹침이 남으면 재이동 종료
	FHitResult Hit(1.0f);
	if (MoveUpdatedComponent(Delta, NewRotation, true, &Hit) || Hit.bStartPenetrating)
	{
		return;
	}

	HandleImpact(Hit, 0.0f, Delta);
	const bool bHorizontalMove = std::abs(Delta.Z) <= KINDA_SMALL_NUMBER;
	const float RemainingTime = 1.0f - Hit.Time; // 첫 충돌 뒤 남은 이동 비율
	FVector Normal = Hit.ImpactNormal;

	if (bHorizontalMove && IsMovingOnGround() && IsWalkable(Hit))
	{
		// 첫 보행면의 기울기에 맞춘 남은 XY 이동량의 Z 보정
		FVector RampDelta = Delta * RemainingTime;
		RampDelta.Z = -(Normal.X * RampDelta.X + Normal.Y * RampDelta.Y) / Normal.Z;

		FHitResult RampHit(1.0f);
		if (!MoveUpdatedComponent(RampDelta, NewRotation, true, &RampHit) && IsWalkable(RampHit))
		{
			// 두 번째 충돌 뒤 남은 이동량과 기존 수평 방향 유지
			FVector RetryDelta = RampDelta * (1.0f - RampHit.Time);
			const FVector& NextNormal = RampHit.ImpactNormal;
			const float NextZ = -(NextNormal.X * RetryDelta.X + NextNormal.Y * RetryDelta.Y) / NextNormal.Z;

			// 두 보행면을 따라가는 데 필요한 Z 중 큰 값으로 한 번 더 스윕
			RetryDelta.Z = std::max(RetryDelta.Z, NextZ);
			MoveUpdatedComponent(RetryDelta, NewRotation, true, nullptr);
		}
		return;
	}

	if (bHorizontalMove && IsMovingOnGround() && MaxStepHeight > KINDA_SMALL_NUMBER && !IsWalkable(Hit))
	{
		// 수직 계단 턱(<= MaxStepHeight)에 막히면 UE StepUp 패턴(상승 -> 전진 -> 하강 착지)으로 자연스럽게 오른다
		const FVector OrigLoc = UpdatedComponent->GetWorldLocation();
		FHitResult UpHit(1.0f);
		MoveUpdatedComponent(FVector(0.0f, 0.0f, MaxStepHeight), NewRotation, true, &UpHit);
		const float StepUpDist = UpdatedComponent->GetWorldLocation().Z - OrigLoc.Z;
		if (StepUpDist > 1.0f)
		{
			const FVector HorizDir = FVector(Delta.X, Delta.Y, 0.0f).GetSafeNormal();
			const FVector IntoStep = FVector(-Normal.X, -Normal.Y, 0.0f).GetSafeNormal();
			const float TowardStep = HorizDir.Dot(IntoStep);
			float ForwardDistance = std::max(1.5f, Delta.Size() * RemainingTime);
			if (TowardStep > KINDA_SMALL_NUMBER)
			{
				// 디딤판 모서리가 바닥 검사 구의 보행 가능 범위에 들어올 만큼 전진한다.
				const float Radius = GetCapsuleRadius();
				const float Angle = std::clamp(WalkableFloorAngle, 0.0f, 90.0f);
				const float WalkableEdgeOffset = Radius * FloorProbeRadiusScale * std::sin(FMath::DegreesToRadians(Angle));
				const float EdgeDistance = (Hit.ImpactPoint - OrigLoc).Dot(IntoStep);
				const float ProbeDistance = (EdgeDistance - WalkableEdgeOffset + 0.6f) / TowardStep;
				ForwardDistance = std::max(ForwardDistance, std::min(ProbeDistance, Radius));
			}

			FHitResult FwdHit(1.0f);
			MoveUpdatedComponent(HorizDir * ForwardDistance, NewRotation, true, &FwdHit);

			FHitResult DownHit(1.0f);
			MoveUpdatedComponent(FVector(0.0f, 0.0f, -(StepUpDist + 2.0f)), NewRotation, true, &DownHit);

			const FVector NewLoc = UpdatedComponent->GetWorldLocation();
			const float HeightGain = NewLoc.Z - OrigLoc.Z;
			const float Progress = (NewLoc.X - OrigLoc.X) * HorizDir.X + (NewLoc.Y - OrigLoc.Y) * HorizDir.Y;
			if (DownHit.bBlockingHit && IsWalkable(DownHit) &&
			    HeightGain > 0.1f && HeightGain <= MaxStepHeight + 1.0f && Progress > 0.05f)
			{
				return;
			}
		}

		// 오를 수 없는 벽이면 원래 위치로 복구하고 일반 벽 슬라이드로 진행한다
		Super::MoveUpdatedComponent(OrigLoc - UpdatedComponent->GetWorldLocation(), NewRotation, false, nullptr);
	}

	if (bHorizontalMove)
	{
		// 급경사의 3D 노멀로 투영하면 수평 입력에도 위쪽 이동이 생길 수 있으므로 노멀의 Z 제거
		// 수평 노멀로 면 안쪽 성분만 제거해 옆으로 미끄러지는 이동 허용
		Normal.Z = 0.0f;
		Normal = Normal.GetSafeNormal();
	}

	// 표면 안으로 들어가는 속도와 이동 성분 제거
	const float VDotN = Velocity.Dot(Normal);
	if (VDotN < 0.0f)
	{
		Velocity = Velocity - Normal * VDotN;
	}

	const FVector Slide = ComputeSlideVector(Delta, RemainingTime, Normal, Hit);
	if (Slide.SizeSquared() > SMALL_NUMBER)
	{
		MoveUpdatedComponent(Slide, NewRotation, true, nullptr);
	}
}
