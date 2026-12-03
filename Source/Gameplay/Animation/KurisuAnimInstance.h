#pragma once

#include "Animation/AnimInstance.h"
#include "Animation/AnimNode_BlendSpacePlayer.h"
#include "Animation/AnimNode_SequencePlayer.h"
#include "Animation/AnimNode_StateMachine.h"
#include "Animation/AnimNode_TwoWayBlend.h"
#include "KurisuAnimInstance.generated.h"

// Sample the airborne part of Jump using capsule velocity; long falls hold the falling pose.
struct FAnimNode_KurisuJumpPose : public FAnimNode_SequencePlayer
{
	float SampleTime = 0.58f;
	void Initialize(const FAnimationInitializeContext&) override { CurrentTime = PrevTime = SampleTime; }
	void Update(const FAnimationUpdateContext&) override { PrevTime = CurrentTime; CurrentTime = SampleTime; }
};

UCLASS()
class UKurisuAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

protected:
	virtual void NativeInitializeAnimation() override;
	virtual void NativeUpdateAnimation(float DeltaSeconds) override;

private:
	FAnimNode_StateMachine StateMachine;
	FAnimNode_SequencePlayer IdlePlayer;
	FAnimNode_BlendSpacePlayer MovementPlayer;
	FAnimNode_TwoWayBlend Locomotion;
	FAnimNode_KurisuJumpPose JumpPlayer;
	bool bGraphBuilt = false;
	bool bInAir = false;
};
