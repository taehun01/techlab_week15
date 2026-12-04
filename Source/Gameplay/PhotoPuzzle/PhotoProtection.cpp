#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"

#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor.h"
#include "Render/Material.h"

void UPhotoProtectionComponent::BeginPlay()
{
	UActorComponent::BeginPlay();
	if (bShowProtectedLook)
		ApplyProtectedLook();
}

void UPhotoProtectionComponent::ApplyProtectedLook()
{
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
			UMaterial* Tinted = UMaterial::CreateInstance(Source);
			Tinted->BaseColor = FVector4(Source->BaseColor.X * ProtectedTint.X, Source->BaseColor.Y * ProtectedTint.Y,
				Source->BaseColor.Z * ProtectedTint.Z, Source->BaseColor.W);
			Mesh->SetMaterial(Slot, Tinted);
		}
	}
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
}
