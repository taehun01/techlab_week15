#pragma once

#include "Gameplay/MyCharacter.h"
#include "KurisuCharacter.generated.h"

// Engine Kurisu: capsule movement with an in-place animation set and third-person camera.
UCLASS()
class AKurisuCharacter : public AMyCharacter
{
	GENERATED_BODY()

public:
	AKurisuCharacter();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	static constexpr const char* DefaultMeshPath = "Engine/Models/Kurisu/Kurisu.fbx.bin";
	// Measured root travel speeds of the bundled Walk and Run source clips, in cm/s.
	static constexpr float WalkAnimationSpeed = 146.02f;
	static constexpr float RunAnimationSpeed = 328.39f;

	UPROPERTY(EditAnywhere)
	float WalkSpeed = WalkAnimationSpeed;
	UPROPERTY(EditAnywhere)
	float RunSpeed = RunAnimationSpeed;

protected:
	virtual UAnimInstance* CreateDefaultAnimInstance() override;

private:
	void EnsureDefaultMesh();
};
