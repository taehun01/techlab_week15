#include "EnginePCH.h"
#include "Gameplay/Animation/KurisuAnimInstance.h"
#include "Gameplay/KurisuCharacter.h"
#include "Components/CharacterMovementComponent.h"
#include "Asset/AssetManager.h"
#include <algorithm>

void UKurisuAnimInstance::NativeInitializeAnimation()
{
	RootNode = &StateMachine;
	SetRootMotionMode(ERootMotionMode::NoRootMotionExtraction);
	if (bGraphBuilt)
		return;
	bGraphBuilt = true;
	auto Load = [](const char* Name)
	{
		const FString Path = FString("Engine/Models/Kurisu/Animations/") + Name + ".anim.bin";
		auto* Sequence = UAssetManager::Get().LoadAnimSequence(Path);
		if (!Sequence)
			KRS_LOG(Error, "Kurisu animation could not be loaded: {}", Path);
		return Sequence;
	};
	IdlePlayer.Sequence = Load("Kurisu_Idle");
	IdlePlayer.bLooping = true;
	auto* Walk = Load("Kurisu_Walking");
	auto* Run = Load("Kurisu_Running");
	auto* Movement = NewObject<UBlendSpace1D>();
	if (Walk)
		Movement->AddSample(Walk, FVector(AKurisuCharacter::WalkAnimationSpeed, 0.0f, 0.0f));
	if (Run)
		Movement->AddSample(Run, FVector(AKurisuCharacter::RunAnimationSpeed, 0.0f, 0.0f));
	MovementPlayer.BlendSpace = Movement;
	// Idle has a 16-second clip; it must keep its own clock instead of slowing the gait cycle.
	Locomotion.A.SetLinkNode(&IdlePlayer);
	Locomotion.B.SetLinkNode(&MovementPlayer);
	JumpPlayer.Sequence = Load("Kurisu_Jump");
	const int32 Ground = StateMachine.AddState("Locomotion", &Locomotion);
	const int32 Air = StateMachine.AddState("Jump", &JumpPlayer);
	StateMachine.SetInitialState(Ground);
	FAnimTransitionDesc Takeoff;
	Takeoff.From = Ground;
	Takeoff.To = Air;
	Takeoff.CrossfadeDuration = 0.1f;
	Takeoff.Rule = [this](const FAnimTransitionContext&) { return bInAir; };
	StateMachine.AddTransition(Takeoff);
	FAnimTransitionDesc Land;
	Land.From = Air;
	Land.To = Ground;
	Land.CrossfadeDuration = 0.15f;
	Land.Rule = [this](const FAnimTransitionContext&) { return !bInAir; };
	StateMachine.AddTransition(Land);
}

void UKurisuAnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
	const auto* Character = Cast<ACharacter>(TryGetPawnOwner());
	const FVector Velocity = Character ? Character->GetVelocity() : FVector::ZeroVector;
	const float Speed = FVector(Velocity.X, Velocity.Y, 0.0f).Size();
	MovementPlayer.X = Speed;
	Locomotion.Alpha = std::clamp(Speed / AKurisuCharacter::WalkAnimationSpeed, 0.0f, 1.0f);
	bInAir = Character && Character->IsFalling();
	const float JumpSpeed = Character ? std::max(Character->CharacterMovementComponent->JumpZVelocity, 1.0f) : 420.0f;
	const float VerticalPhase = std::clamp(Velocity.Z / JumpSpeed, -1.0f, 1.0f);
	// Source clip: takeoff 0.58s, apex 0.83s, contact 1.07s.
	JumpPlayer.SampleTime = VerticalPhase >= 0.0f
	    ? FMath::Lerp(0.83f, 0.58f, VerticalPhase)
	    : FMath::Lerp(0.83f, 1.07f, -VerticalPhase);
}
