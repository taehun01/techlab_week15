#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"

#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor.h"
#include "Render/Material.h"

#include <algorithm>

UPhotoProtectionComponent::UPhotoProtectionComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

void UPhotoProtectionComponent::BeginPlay()
{
	UActorComponent::BeginPlay();
	if (bShowProtectedLook)
		EnsureDynamicMaterials();
}

void UPhotoProtectionComponent::EndPlay()
{
	for (UMaterial* Material : DynamicMaterials)
		if (Material)
			Material->PaintReveal = -1.0f;
	DynamicMaterials.Reset();
	RevealElapsed = -1.0f;
	UActorComponent::EndPlay();
}

void UPhotoProtectionComponent::EnsureDynamicMaterials()
{
	if (!DynamicMaterials.IsEmpty())
		return;

	AActor* Owner = GetOwner();
	if (!Owner)
		return;

	// 원래 머티리얼(텍스처 포함)을 복제해 색만 곱한다. 공유 에셋은 건드리지 않는다
	for (UActorComponent* Component : Owner->GetComponents())
	{
		auto* Mesh = Cast<UStaticMeshComponent>(Component);
		if (!Mesh || Mesh->IsEditorIcon())
			continue;
		for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
		{
			const UMaterial* Source = Mesh->GetMaterial(Slot);
			if (!Source)
				continue;
			UMaterial* Instance = UMaterial::CreateInstance(Source);
			if (bShowProtectedLook)
			{
				Instance->BaseColor = FVector4(
					Source->BaseColor.X * ProtectedTint.X,
					Source->BaseColor.Y * ProtectedTint.Y,
					Source->BaseColor.Z * ProtectedTint.Z,
					Source->BaseColor.W);
			}
			Mesh->SetMaterial(Slot, Instance);
			DynamicMaterials.Add(Instance);
		}
	}
}

void UPhotoProtectionComponent::TriggerBlockedEffect()
{
	if (PaintRevealDuration <= 0.0f)
		return;
	EnsureDynamicMaterials();
	RevealElapsed = 0.0f;
	for (UMaterial* Material : DynamicMaterials)
		if (Material)
			Material->PaintReveal = 0.0f;
}

void UPhotoProtectionComponent::TickComponent(float DeltaTime)
{
	UActorComponent::TickComponent(DeltaTime);

	if (RevealElapsed < 0.0f)
		return;

	RevealElapsed += DeltaTime;
	const float Duration = std::max(PaintRevealDuration, 0.05f);
	const float T = std::clamp(RevealElapsed / Duration, 0.0f, 1.0f);
	// 부드럽게 퍼져 차오르는 Smoothstep 진행률
	const float Reveal = T * T * (3.0f - 2.0f * T);

	if (RevealElapsed >= Duration)
	{
		RevealElapsed = -1.0f;
		for (UMaterial* Material : DynamicMaterials)
			if (Material)
				Material->PaintReveal = -1.0f;
		return;
	}

	for (UMaterial* Material : DynamicMaterials)
		if (Material)
			Material->PaintReveal = Reveal;
}

namespace PhotoProtection
{
	const UPhotoProtectionComponent* Find(const AActor* Actor)
	{
		if (!Actor)
			return nullptr;
		for (UActorComponent* Component : Actor->GetComponents())
			if (const auto* Protection = Cast<UPhotoProtectionComponent>(Component))
				return Protection;
		return nullptr;
	}

	UPhotoProtectionComponent* FindMutable(AActor* Actor)
	{
		if (!Actor)
			return nullptr;
		for (UActorComponent* Component : Actor->GetComponents())
			if (auto* Protection = Cast<UPhotoProtectionComponent>(Component))
				return Protection;
		return nullptr;
	}

	bool CanCapture(const AActor* Actor)
	{
		const UPhotoProtectionComponent* Protection = Find(Actor);
		return !Protection || !Protection->bBlockCapture;
	}

	bool CanOverwrite(const AActor* Actor)
	{
		const UPhotoProtectionComponent* Protection = Find(Actor);
		return !Protection || !Protection->bBlockOverwrite;
	}

	void TriggerBlockedEffect(AActor* Actor)
	{
		if (UPhotoProtectionComponent* Protection = FindMutable(Actor))
			Protection->TriggerBlockedEffect();
	}
}
