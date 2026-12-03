#include "EnginePCH.h"
#include "Gameplay/KurisuCharacter.h"
#include "Gameplay/Animation/KurisuAnimInstance.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Asset/AssetManager.h"
#include "Core/Misc/Paths.h"
#include "Input/KeyCode.h"
#include "Render/SkeletalMesh.h"

AKurisuCharacter::AKurisuCharacter()
{
	CapsuleComponent->CapsuleHalfHeight = 84.0f;
	CapsuleComponent->CapsuleRadius = 35.0f;
	SkeletalMeshComponent->SetRelativeLocation(FVector(0.0f, 0.0f, -84.0f));
	SkeletalMeshComponent->SetCollisionProfileName(FName("NoCollision"));
	CharacterMovementComponent->MaxWalkSpeed = WalkSpeed;
	CharacterMovementComponent->JumpZVelocity = 420.0f;
	CharacterMovementComponent->AirControl = 0.5f;
	SpringArmComponent->SetRelativeLocation(FVector(0.0f, 0.0f, 45.0f));
	SpringArmComponent->TargetArmLength = 350.0f;
	SpringArmComponent->bEnableCameraLag = true;
	SpringArmComponent->CameraLagSpeed = 14.0f;
	if (FPaths::HasProject())
	{
		EnsureDefaultMesh();
		SkeletalMeshComponent->SetAnimInstance(CreateDefaultAnimInstance());
	}
}

void AKurisuCharacter::EnsureDefaultMesh()
{
	if (!SkeletalMeshComponent->GetSkeletalMesh())
	{
		if (auto* Mesh = UAssetManager::GetAssetByPath<USkeletalMesh>(DefaultMeshPath))
			SkeletalMeshComponent->SetSkeletalMesh(Mesh);
		else
			KRS_LOG(Error, "Kurisu mesh could not be loaded: {}", DefaultMeshPath);
	}
}

void AKurisuCharacter::BeginPlay()
{
	EnsureDefaultMesh();
	Super::BeginPlay();
}

void AKurisuCharacter::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const APlayerController* Controller = GetController();
	const bool bRun = Controller && Controller->IsKeyDown(static_cast<int32>(EKeyCode::Shift));
	CharacterMovementComponent->MaxWalkSpeed = std::max(0.0f, bRun ? RunSpeed : WalkSpeed);
}

UAnimInstance* AKurisuCharacter::CreateDefaultAnimInstance()
{
	return NewObject<UKurisuAnimInstance>(SkeletalMeshComponent);
}
