#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"

#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Render/Material.h"

#include <algorithm>

namespace
{
	// Box 변환(위치·회전·스케일)과 반크기 Extent로 만든 기울어진 박스를 감싸는 월드 AABB
	FBox GetWorldBoxBounds(const FTransform& Box, const FVector& Extent)
	{
		const FVector Scaled(Extent.X * std::abs(Box.Scale.X), Extent.Y * std::abs(Box.Scale.Y), Extent.Z * std::abs(Box.Scale.Z));
		FBox Result{Box.Location, Box.Location};
		for (int32 Corner = 0; Corner < 8; ++Corner)
		{
			const FVector Local((Corner & 1) ? Scaled.X : -Scaled.X, (Corner & 2) ? Scaled.Y : -Scaled.Y,
				(Corner & 4) ? Scaled.Z : -Scaled.Z);
			const FVector Point = Box.Location + Box.Rotation.RotateVector(Local);
			Result.Min = FVector(std::min(Result.Min.X, Point.X), std::min(Result.Min.Y, Point.Y), std::min(Result.Min.Z, Point.Z));
			Result.Max = FVector(std::max(Result.Max.X, Point.X), std::max(Result.Max.Y, Point.Y), std::max(Result.Max.Z, Point.Z));
		}
		return Result;
	}

	bool Overlaps(const FBox& A, const FBox& B)
	{
		return A.Min.X < B.Max.X && A.Max.X > B.Min.X &&
			A.Min.Y < B.Max.Y && A.Max.Y > B.Min.Y &&
			A.Min.Z < B.Max.Z && A.Max.Z > B.Min.Z;
	}
}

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

	const AActor* FindOverwriteBlocker(UWorld& World, const FTransform& Box, const FVector& Extent)
	{
		const FBox Placement = GetWorldBoxBounds(Box, Extent);
		for (ULevel* Level : World.GetLevels())
		{
			if (!Level)
				continue;
			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor || World.IsPendingDestroy(Actor) || CanOverwrite(Actor))
					continue;
				for (UActorComponent* Component : Actor->GetComponents())
				{
					const auto* Primitive = Cast<UPrimitiveComponent>(Component);
					if (Primitive && Overlaps(Placement, Primitive->CalcBounds()))
						return Actor;
				}
			}
		}
		return nullptr;
	}
}
