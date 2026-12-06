#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoCuttableComponent.h"

#include "Asset/AssetManager.h"
#include "Components/StaticMeshComponent.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Actor/StaticMeshActor.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"
#include "Physics/BodySetup.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderCommand.h"

#include <format>

namespace
{
	constexpr float CaptureClipTolerance = 0.001f;

	struct FResolvedCutSolid
	{
		const FMeshCutSolid* Solid = nullptr;
		EMeshCutSolidInitError InitError = EMeshCutSolidInitError::None;
		EMeshSubtractResult ErrorStatus = EMeshSubtractResult::UnsupportedMesh;
		FString FailureReason;
		bool bUsedRemnantRecut = false;
		bool bHadInitialCache = false;
		double DecomposeMs = 0.0;
	};

	FString GetStaticMeshLabel(const UStaticMesh* Mesh)
	{
		if (!Mesh)
			return "None";
		if (!Mesh->GetPath().empty())
			return Mesh->GetPath();
		if (!Mesh->SourceObjPath.empty())
			return Mesh->SourceObjPath;
		return Mesh->GetName();
	}

	EFrustumTest ClassifyBoundsInVolume(const FFrustumPlanes& Volume, const UPrimitiveComponent& Component)
	{
		uint32 PlaneMask = FrustumAllPlanesMask;
		return ClassifyBoxInFrustum(Component.CalcBounds(), Volume, PlaneMask);
	}

	FString GetSolidInitFailureReason(const FMeshCutSolidInitResult& Init)
	{
		if (!Init.ErrorMessage.empty())
			return Init.ErrorMessage;
		switch (Init.Error)
		{
		case EMeshCutSolidInitError::InvalidMeshData:
			return "Invalid mesh data";
		case EMeshCutSolidInitError::NonFiniteVertex:
			return "Mesh contains non-finite vertices";
		case EMeshCutSolidInitError::DegenerateTriangle:
			return "Mesh contains degenerate triangles";
		case EMeshCutSolidInitError::OpenOrNonManifold:
			return "Mesh is open or non-manifold";
		case EMeshCutSolidInitError::NonPositiveVolume:
			return "Mesh has non-positive volume";
		case EMeshCutSolidInitError::DecompositionFailed:
			return "Convex cell decomposition failed";
		default:
			return "Unsupported geometry";
		}
	}

	FResolvedCutSolid ResolveCurrentCutSolid(const UStaticMesh& Source, const FMeshCutSolid* ExistingSolid)
	{
		FResolvedCutSolid Out;
		if (ExistingSolid)
		{
			Out.Solid = ExistingSolid;
			Out.bUsedRemnantRecut = true;
			Out.bHadInitialCache = true;
			return Out;
		}
		const bool bHadCache = Source.HasInitialCutSolidCache();
		Out.bHadInitialCache = bHadCache;
		const uint64 StartCycles = FPlatformTime::GetCycles64();
		const FMeshCutSolidInitResult& Init = Source.GetOrCreateInitialCutSolid();
		const double ElapsedMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - StartCycles);
		Out.DecomposeMs = bHadCache ? 0.0 : ElapsedMs;
		if (!Init.IsValid())
		{
			Out.InitError = Init.Error;
			Out.ErrorStatus = GetMeshCutSolidInitSubtractResult(Init.Error);
			Out.FailureReason = GetSolidInitFailureReason(Init);
			return Out;
		}
		Out.Solid = Init.Solid.get();
		return Out;
	}

	void CopyEffectiveBodySettings(const UStaticMeshComponent& Source, FBodyInstance& OutSettings)
	{
		if (Source.UsesDefaultCollision() && !Source.IsPhysicsStateCreated())
		{
			if (const UBodySetup* Setup = Source.GetBodySetup())
			{
				OutSettings.CopyBodyInstancePropertiesFrom(Setup->DefaultInstance);
				OutSettings.bSimulatePhysics = false;
				return;
			}
		}
		OutSettings.CopyBodyInstancePropertiesFrom(Source.GetBodyInstance());
		OutSettings.bSimulatePhysics = false;
	}

	UMaterial* MakeDebugPhotoMaterial(const FVector4& Color, EMaterialBlendMode BlendMode)
	{
		const auto* Base = RenderCommand::IsInitialized()
			? UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial")
			: Cast<UMaterial>(UAssetManager::FindLoadedAsset("DefaultMaterial"));
		if (!Base)
			return nullptr;

		UMaterial* Material = UMaterial::CreateInstance(Base);
		Material->BaseColor = Color;
		Material->BlendMode = BlendMode;
		Material->ShadingModel = EMaterialShadingModel::Unlit;
		Material->SyncLegacyStates();
		return Material;
	}

	void DetachOwnedMeshFromComponent(UStaticMeshComponent* Comp, const UStaticMesh* OwnedMesh)
	{
		if (Comp && OwnedMesh && Comp->GetStaticMesh() == OwnedMesh)
			Comp->SetStaticMesh(nullptr);
	}
}

UPhotoCuttableComponent::UPhotoCuttableComponent() = default;

UPhotoCuttableComponent::~UPhotoCuttableComponent()
{
	DetachOwnedMeshFromComponent(DebugCutState.TargetMesh.Get(), DebugCutState.ResultMesh.get());
	DetachOwnedMeshFromComponent(PhotoResultComponent.Get(), PhotoResultMesh.get());
	DetachOwnedMeshFromComponent(TargetMeshComponent.Get(), PhotoResultMesh.get());
	for (const auto& Entry : PhotoCutHistory)
	{
		DetachOwnedMeshFromComponent(Entry->PreviousComponent.Get(), Entry->PreviousMesh.get());
		DetachOwnedMeshFromComponent(TargetMeshComponent.Get(), Entry->PreviousMesh.get());
	}
	DebugCutState.ResultMesh.reset();
	DebugCutState.CutMaterial.reset();
	DebugCutState.ShellMaterial.reset();
	PhotoResultMesh.reset();
	PhotoCutHistory.Empty();
	PhotoCutSolid.reset();
}

void UPhotoCuttableComponent::BeginPlay()
{
	Super::BeginPlay();

	UStaticMeshComponent* TargetMesh = GetTargetMeshComponent();
	UStaticMesh* Source = TargetMesh ? TargetMesh->GetStaticMesh() : nullptr;
	const FVector Extent = DebugCutHalfExtent;
	if (DebugCutState.SourceMesh || !TargetMesh || !Source || Extent.X <= 0.0f || Extent.Y <= 0.0f || Extent.Z <= 0.0f)
		return;

	// This PIE fixture uses a box centered at the mesh origin in mesh-local units.
	const FPlane Planes[] = {
		{XAxisVector, Extent.X}, {-XAxisVector, Extent.X},
		{YAxisVector, Extent.Y}, {-YAxisVector, Extent.Y},
		{ZAxisVector, Extent.Z}, {-ZAxisVector, Extent.Z}
	};
	FStaticMeshData Result;
	int32 CutSlot = INDEX_NONE;
	const auto Status = SubtractVolumeFromClosedConvexMesh(Source->GetMeshData(), Planes, CaptureClipTolerance,
		Result, CutSlot);
	DebugCutState.SourceCollision.CopyBodyInstancePropertiesFrom(TargetMesh->GetBodyInstance());
	DebugCutState.bSourceUsedDefaultCollision = TargetMesh->UsesDefaultCollision();
	DebugCutState.SourceMeshMobility = TargetMesh->GetMobility();
	DebugCutState.bSourceVisible = TargetMesh->IsVisible();
	if (Status == EMeshSubtractResult::Removed)
	{
		DebugCutState.SourceMesh = Source;
		DebugCutState.TargetMesh = TargetMesh;
		TargetMesh->SetStaticMesh(nullptr);
		TargetMesh->SetCollisionProfileName(FName("NoCollision"));
		return;
	}
	if (Status != EMeshSubtractResult::Subtracted)
	{
		if (Status != EMeshSubtractResult::Unchanged)
			KRS_LOG(Warning, "[PhotoPuzzle] Debug volume subtraction failed ({})", static_cast<int32>(Status));
		return;
	}

	TUniquePtr<UStaticMesh> OwnedCutMesh = PhotoCuttable::CreatePhotoMesh(
		TargetMesh, std::move(Result), Source->Materials, INDEX_NONE);
	if (!OwnedCutMesh)
	{
		KRS_LOG(Warning, "[PhotoPuzzle] Could not upload the debug volume subtraction mesh");
		return;
	}
	if (bDebugShowCavity)
	{
		DebugCutState.ShellMaterial.reset(MakeDebugPhotoMaterial(FVector4(0.2f, 0.65f, 0.9f, 0.23f), EMaterialBlendMode::Translucent));
		if (DebugCutState.ShellMaterial)
		{
			for (int32 Slot = 0; Slot < OwnedCutMesh->Materials.Num(); ++Slot)
				OwnedCutMesh->Materials[Slot] = DebugCutState.ShellMaterial.get();
		}
	}
	if (CutSlot != INDEX_NONE && CutSlot < OwnedCutMesh->Materials.Num())
	{
		DebugCutState.CutMaterial.reset(MakeDebugPhotoMaterial(FVector4(1.0f, 0.43f, 0.08f, 1.0f), EMaterialBlendMode::Opaque));
		if (DebugCutState.CutMaterial)
			OwnedCutMesh->Materials[CutSlot] = DebugCutState.CutMaterial.get();
	}
	OwnedCutMesh->RebuildRenderData();
	OwnedCutMesh->UseRuntimeTriangleMeshCollision();

	TargetMesh->SetMobility(EComponentMobility::Static);
	if (!TargetMesh->TrySetStaticMeshWithCollision(OwnedCutMesh.get(), FName("BlockAll")))
	{
		TargetMesh->SetMobility(DebugCutState.SourceMeshMobility);
		DebugCutState.CutMaterial.reset();
		DebugCutState.ShellMaterial.reset();
		KRS_LOG(Warning, "[PhotoPuzzle] Could not register the debug volume subtraction collision");
		return;
	}
	DebugCutState.ResultMesh = std::move(OwnedCutMesh);
	DebugCutState.SourceMesh = Source;
	DebugCutState.TargetMesh = TargetMesh;
}

void UPhotoCuttableComponent::EndPlay()
{
	AActor* Owner = GetOwner();
	UStaticMeshComponent* TargetMesh = GetTargetMeshComponent();
	if (UStaticMeshComponent* ResultComp = PhotoResultComponent.Get())
	{
		DetachOwnedMeshFromComponent(ResultComp, PhotoResultMesh.get());
		if (Owner && ResultComp != TargetMesh)
			Owner->DestroyComponent(ResultComp);
		PhotoResultComponent.Reset();
	}
	DetachOwnedMeshFromComponent(TargetMesh, PhotoResultMesh.get());
	PhotoResultMesh.reset();

	for (const auto& Entry : PhotoCutHistory)
	{
		UStaticMeshComponent* PrevComp = Entry->PreviousComponent.Get();
		DetachOwnedMeshFromComponent(PrevComp, Entry->PreviousMesh.get());
		DetachOwnedMeshFromComponent(TargetMesh, Entry->PreviousMesh.get());
		if (Owner && PrevComp && PrevComp != TargetMesh)
			Owner->DestroyComponent(PrevComp);
	}
	PhotoCutHistory.Empty();
	PhotoCutSolid.reset();
	ActiveCutState = EPhotoActiveCutState::Intact;

	if (DebugCutState.SourceMesh)
	{
		if (UStaticMeshComponent* RestoreMesh = DebugCutState.TargetMesh.Get())
		{
			RestoreMesh->SetCollisionProfileName(FName("NoCollision"));
			RestoreMesh->SetStaticMesh(DebugCutState.SourceMesh);
			RestoreMesh->SetMobility(DebugCutState.SourceMeshMobility);
			RestoreMesh->SetVisibility(DebugCutState.bSourceVisible);
			RestoreMesh->GetBodyInstance().CopyBodyInstancePropertiesFrom(DebugCutState.SourceCollision);
			RestoreMesh->SetUseDefaultCollision(DebugCutState.bSourceUsedDefaultCollision);
			RestoreMesh->RecreatePhysicsState();
		}
		DebugCutState.SourceMesh = nullptr;
		DebugCutState.TargetMesh.Reset();
		DebugCutState.ResultMesh.reset();
		DebugCutState.CutMaterial.reset();
		DebugCutState.ShellMaterial.reset();
	}
	Super::EndPlay();
}

void UPhotoCuttableComponent::SetTargetMeshComponent(UStaticMeshComponent* InTargetMesh)
{
	if (InTargetMesh && InTargetMesh->GetOwner() != GetOwner())
		return;
	TargetMeshComponent = InTargetMesh;
}

UStaticMeshComponent* UPhotoCuttableComponent::GetTargetMeshComponent() const
{
	const AActor* Owner = GetOwner();
	if (!Owner)
		return nullptr;

	if (UStaticMeshComponent* Explicit = TargetMeshComponent.Get())
	{
		if (Explicit->GetOwner() == Owner)
			return Explicit;
	}

	if (!TargetMeshName.IsNone())
		return Cast<UStaticMeshComponent>(Owner->FindComponentByName(TargetMeshName));

	if (const auto* StaticActor = Cast<AStaticMeshActor>(Owner))
	{
		if (UStaticMeshComponent* DefaultMesh = StaticActor->GetStaticMeshComponent())
			return DefaultMesh;
	}

	if (auto* RootMesh = Cast<UStaticMeshComponent>(Owner->GetRootComponent()))
	{
		if (!RootMesh->IsEditorIcon())
			return RootMesh;
	}

	const UStaticMeshComponent* ActiveResult = PhotoResultComponent.Get();
	for (UActorComponent* Component : Owner->GetComponents())
	{
		auto* MeshComp = Cast<UStaticMeshComponent>(Component);
		if (!MeshComp || MeshComp->IsEditorIcon() || MeshComp == ActiveResult)
			continue;
		bool bInHistory = false;
		for (const auto& Entry : PhotoCutHistory)
		{
			if (Entry->PreviousComponent.Get() == MeshComp)
			{
				bInHistory = true;
				break;
			}
		}
		if (!bInHistory)
			return MeshComp;
	}
	return nullptr;
}

const UStaticMeshComponent* UPhotoCuttableComponent::GetMesh() const
{
	if (const UStaticMeshComponent* Result = PhotoResultComponent.Get())
		return Result;
	return GetTargetMeshComponent();
}

UStaticMeshComponent* UPhotoCuttableComponent::GetMesh()
{
	if (UStaticMeshComponent* Result = PhotoResultComponent.Get())
		return Result;
	return GetTargetMeshComponent();
}

FString UPhotoCuttableComponent::GetAssetLabel() const
{
	const AActor* Owner = GetOwner();
	const UStaticMeshComponent* MeshComp = GetMesh();
	const UStaticMesh* StaticMesh = MeshComp ? MeshComp->GetStaticMesh() : nullptr;
	return std::format("{} ({})", Owner ? Owner->GetName() : FString("None"), GetStaticMeshLabel(StaticMesh));
}

bool UPhotoCuttableComponent::ResolveCutPath(const FFrustumPlanes& WorldVolume, bool bCheckVisibilityAndBounds,
	FResolvedCutPath& OutPath) const
{
	OutPath = {};
	if (ActiveCutState == EPhotoActiveCutState::Removed)
	{
		OutPath.bUnchanged = true;
		return true;
	}

	const UStaticMeshComponent* Source = GetMesh();
	const UStaticMesh* StaticMesh = Source ? Source->GetStaticMesh() : nullptr;
	if (!StaticMesh)
	{
		OutPath.bUnchanged = true;
		return true;
	}

	const EFrustumTest BoundsTest = ClassifyBoundsInVolume(WorldVolume, *Source);
	if (bCheckVisibilityAndBounds)
	{
		if ((!Source->IsShown(true) && !Source->IsQueryCollisionEnabled()) ||
			BoundsTest == EFrustumTest::Outside)
		{
			OutPath.bUnchanged = true;
			return true;
		}
	}
	else if (BoundsTest == EFrustumTest::Outside)
	{
		OutPath.bUnchanged = true;
		return true;
	}

	const FMatrix MeshToWorld = Source->GetWorldMatrix();
	const float Determinant = MeshToWorld.Determinant();
	if (Determinant == 0.0f || !std::isfinite(Determinant))
	{
		OutPath.ErrorStatus = EMeshSubtractResult::Failed;
		OutPath.FailureReason = "Non-invertible mesh world transform";
		return false;
	}

	OutPath.StaticMesh = StaticMesh;
	OutPath.LocalVolume = PhotoAsset::ToLocalVolume(WorldVolume, MeshToWorld);
	OutPath.bUseSurface = (CutMode == EPhotoCutMode::SurfaceOnly) || (ActiveCutState == EPhotoActiveCutState::Surface);
	if (BoundsTest == EFrustumTest::Inside && CutMode != EPhotoCutMode::SolidOnly)
	{
		OutPath.bFullyInside = true;
		return true;
	}
	if (OutPath.bUseSurface)
		return true;

	const FResolvedCutSolid SolidInfo = ResolveCurrentCutSolid(*StaticMesh, PhotoCutSolid.get());
	OutPath.bUsedRemnantRecut = SolidInfo.bUsedRemnantRecut;
	OutPath.bHadInitialSolidCache = SolidInfo.bHadInitialCache;
	OutPath.DecomposeMs = SolidInfo.DecomposeMs;
	if (SolidInfo.Solid)
	{
		OutPath.CurrentSolid = SolidInfo.Solid;
		OutPath.bFullyInside = (BoundsTest == EFrustumTest::Inside);
		return true;
	}

	if (CutMode == EPhotoCutMode::Auto && !PhotoCutSolid &&
		SolidInfo.InitError == EMeshCutSolidInitError::OpenOrNonManifold)
	{
		OutPath.bUseSurface = true;
		return true;
	}

	OutPath.ErrorStatus = SolidInfo.ErrorStatus;
	OutPath.FailureReason = SolidInfo.FailureReason;
	return false;
}

bool UPhotoCuttableComponent::IntersectsPhotoVolume(const FFrustumPlanes& WorldVolume, bool* OutSolidInitFailed,
	FString* OutFailureReason) const
{
	if (OutSolidInitFailed)
		*OutSolidInitFailed = false;

	FResolvedCutPath Path;
	if (!ResolveCutPath(WorldVolume, true, Path))
	{
		if (OutSolidInitFailed)
			*OutSolidInitFailed = (Path.ErrorStatus != EMeshSubtractResult::Unchanged);
		if (OutFailureReason)
			*OutFailureReason = std::move(Path.FailureReason);
		return false;
	}
	if (Path.bUnchanged)
		return false;
	if (Path.bFullyInside)
		return true;

	if (!Path.bUseSurface)
		return MeshCutSolidIntersectsVolume(*Path.CurrentSolid, Path.LocalVolume.Planes, CaptureClipTolerance);

	FStaticMeshData UnusedRemaining;
	const EMeshSubtractResult SurfaceStatus = SubtractVolumeFromMeshSurface(
		Path.StaticMesh->GetMeshData(), Path.LocalVolume.Planes, CaptureClipTolerance, UnusedRemaining);
	if (SurfaceStatus == EMeshSubtractResult::Subtracted || SurfaceStatus == EMeshSubtractResult::Removed)
		return true;
	if (SurfaceStatus == EMeshSubtractResult::Unchanged)
		return false;

	if (OutSolidInitFailed)
		*OutSolidInitFailed = true;
	if (OutFailureReason)
		*OutFailureReason = "Surface volume intersection check failed";
	return false;
}

bool UPhotoCuttableComponent::SubtractPhotoVolume(const FFrustumPlanes& WorldVolume,
	FPhotoCutSubtractionResult& OutResult) const
{
	OutResult = {};

	FResolvedCutPath Path;
	if (!ResolveCutPath(WorldVolume, false, Path))
	{
		OutResult.Status = Path.ErrorStatus;
		OutResult.FailureReason = std::move(Path.FailureReason);
		return false;
	}
	if (Path.bUnchanged)
	{
		OutResult.Status = EMeshSubtractResult::Unchanged;
		return true;
	}
	if (Path.bFullyInside)
	{
		OutResult.Status = EMeshSubtractResult::Removed;
		OutResult.bUsedSurfaceCut = Path.bUseSurface;
		return true;
	}

	OutResult.bUsedRemnantRecut = Path.bUsedRemnantRecut;
	OutResult.bHadInitialSolidCache = Path.bHadInitialSolidCache;
	OutResult.DecomposeMs = Path.DecomposeMs;

	if (!Path.bUseSurface)
	{
		FMeshCutTiming CutTiming;
		OutResult.CellsBefore = GetMeshCutSolidCellCount(*Path.CurrentSolid);
		OutResult.Status = SubtractVolumeFromMeshCutSolid(*Path.CurrentSolid, Path.LocalVolume.Planes, CaptureClipTolerance,
			OutResult.RemainingSolid, OutResult.RemainingMesh, OutResult.CutMaterialSlot, nullptr, &CutTiming);
		OutResult.CellCutMs = CutTiming.CellCutMs;
		OutResult.BoundaryBuildMs = CutTiming.BoundaryBuildMs;
		OutResult.CellsAfter = (OutResult.Status == EMeshSubtractResult::Removed || !OutResult.RemainingSolid)
			? 0
			: GetMeshCutSolidCellCount(*OutResult.RemainingSolid);
		if (OutResult.Status == EMeshSubtractResult::Unchanged ||
			OutResult.Status == EMeshSubtractResult::Subtracted ||
			OutResult.Status == EMeshSubtractResult::Removed)
		{
			return true;
		}

		OutResult.FailureReason = OutResult.Status == EMeshSubtractResult::UnsupportedMesh
			? FString("Unsupported mesh geometry")
			: FString("Volume subtraction failed");
		return false;
	}

	OutResult.bUsedSurfaceCut = true;
	OutResult.RemainingSolid.reset();
	OutResult.CutMaterialSlot = INDEX_NONE;
	OutResult.Status = SubtractVolumeFromMeshSurface(
		Path.StaticMesh->GetMeshData(), Path.LocalVolume.Planes, CaptureClipTolerance, OutResult.RemainingMesh);
	if (OutResult.Status == EMeshSubtractResult::Unchanged ||
		OutResult.Status == EMeshSubtractResult::Subtracted ||
		OutResult.Status == EMeshSubtractResult::Removed)
	{
		return true;
	}

	OutResult.FailureReason = "Surface volume subtraction failed";
	return false;
}

UStaticMeshComponent* UPhotoCuttableComponent::StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform,
	const FBodyInstance* Settings, const FMeshCutSolid* MovableSolid)
{
	AActor* Owner = GetOwner();
	if (!Owner)
		return nullptr;

	UStaticMeshComponent* TargetMesh = GetTargetMeshComponent();
	const UStaticMeshComponent* Source = GetMesh();
	const bool bStageOnTarget = TargetMesh && !TargetMesh->IsRegistered() &&
		!TargetMesh->GetBodyInstance().IsValidBodyInstance() && !PhotoResultComponent.IsValid();

	UStaticMeshComponent* Comp = nullptr;
	if (bStageOnTarget)
	{
		Comp = TargetMesh;
		PendingDeferredStage.Component = TargetMesh;
		PendingDeferredStage.PreviousMesh = TargetMesh->GetStaticMesh();
		PendingDeferredStage.PreviousTransform = TargetMesh->GetTransform();
		PendingDeferredStage.PreviousMobility = TargetMesh->GetMobility();
		PendingDeferredStage.bPreviousVisible = TargetMesh->IsVisible();
		PendingDeferredStage.PreviousCollision.CopyBodyInstancePropertiesFrom(TargetMesh->GetBodyInstance());
		PendingDeferredStage.bPreviousUsedDefaultCollision = TargetMesh->UsesDefaultCollision();
		Comp->SetVisibility(false);
		if (Comp->GetAttachParent())
			Comp->SetTransform(RelativeTransform);
	}
	else
	{
		Comp = Cast<UStaticMeshComponent>(Owner->AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
		if (!Comp)
			return nullptr;
		Comp->SetVisibility(false);
		Comp->SetupAttachment(Source ? Source->GetAttachParent() : nullptr, EAttachmentRule::KeepRelative);
		Comp->SetTransform(RelativeTransform);
	}

	auto AbortStage = [&]() -> UStaticMeshComponent*
	{
		CancelStagedPhotoMesh(Comp);
		return nullptr;
	};

	if (MovableSolid)
	{
		if (!Settings)
			return AbortStage();

		Comp->SetMobility(EComponentMobility::Movable);
		// SetStaticMesh calls ApplyDefaultCollision, so assign the render mesh before PrepareConvexCollision.
		Comp->SetStaticMesh(&Result);
		TArray<TArray<FVector>> Hulls = GetMeshCutSolidConvexHulls(*MovableSolid);
		if (!Comp->PrepareConvexCollision(std::move(Hulls), *Settings))
			return AbortStage();
		return Comp;
	}

	if (!Settings && Source && Source->GetCollisionProfileName() == FName("NoCollision"))
	{
		Comp->SetMobility(Source->GetMobility());
		Comp->SetStaticMesh(&Result);
		Comp->SetCollisionProfileName(FName("NoCollision"));
		return Comp;
	}

	Comp->SetMobility(EComponentMobility::Static);
	Result.UseRuntimeTriangleMeshCollision();
	bool bPrepared = false;
	if (Settings)
	{
		bPrepared = Comp->PrepareStaticMeshCollision(Result, *Settings);
	}
	else if (Source && Source->IsRegistered())
	{
		FBodyInstance Inherited;
		CopyEffectiveBodySettings(*Source, Inherited);
		bPrepared = Comp->PrepareStaticMeshCollision(Result, Inherited);
	}
	else
	{
		bPrepared = Comp->PrepareStaticMeshCollision(Result, FName("BlockAll"));
	}

	if (!bPrepared)
		return AbortStage();
	return Comp;
}

void UPhotoCuttableComponent::CancelStagedPhotoMesh(UStaticMeshComponent* Staged)
{
	if (!Staged)
		return;
	if (Staged == PendingDeferredStage.Component.Get())
	{
		Staged->GetBodyInstance().TermBody();
		Staged->SetStaticMesh(PendingDeferredStage.PreviousMesh);
		Staged->SetTransform(PendingDeferredStage.PreviousTransform);
		Staged->SetMobility(PendingDeferredStage.PreviousMobility);
		Staged->SetVisibility(PendingDeferredStage.bPreviousVisible);
		Staged->GetBodyInstance().CopyBodyInstancePropertiesFrom(PendingDeferredStage.PreviousCollision);
		Staged->SetUseDefaultCollision(PendingDeferredStage.bPreviousUsedDefaultCollision);
		PendingDeferredStage.Reset();
		return;
	}
	if (AActor* Owner = GetOwner())
		Owner->DestroyComponent(Staged);
}

void UPhotoCuttableComponent::CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
	std::shared_ptr<const FMeshCutSolid> Solid, bool bCut, bool bSurfaceCut)
{
	if (Replacement && Replacement == PendingDeferredStage.Component.Get())
		PendingDeferredStage.Reset();

	UStaticMeshComponent* TargetMesh = GetTargetMeshComponent();
	UStaticMeshComponent* Source = PhotoResultComponent.Get() ? PhotoResultComponent.Get() : TargetMesh;
	if (bCut)
	{
		auto Previous = std::make_unique<FPhotoCutState>();
		Previous->PreviousSolid = std::move(PhotoCutSolid);
		Previous->PreviousComponent = PhotoResultComponent;
		Previous->PreviousMesh = std::move(PhotoResultMesh);
		Previous->PreviousCutState = ActiveCutState;
		if (Source)
		{
			Previous->SourceCollision.CopyBodyInstancePropertiesFrom(Source->GetBodyInstance());
			Previous->bSourceUsedDefaultCollision = Source->UsesDefaultCollision();
			Previous->bSourceVisible = Source->IsVisible();
		}
		PhotoCutHistory.Add(std::move(Previous));
	}

	PhotoResultMesh = std::move(Result);
	PhotoCutSolid = std::move(Solid);
	if (!Replacement && !PhotoResultMesh)
		ActiveCutState = EPhotoActiveCutState::Removed;
	else if (bSurfaceCut)
		ActiveCutState = EPhotoActiveCutState::Surface;
	else
		ActiveCutState = EPhotoActiveCutState::Solid;

	if (Source && Source != Replacement)
	{
		Source->SetVisibility(false);
		Source->SetSimulatePhysics(false);
		Source->SetCollisionProfileName(FName("NoCollision"));
	}

	PhotoResultComponent = (Replacement && Replacement != TargetMesh) ? Replacement : nullptr;
	if (Replacement)
	{
		Replacement->SetVisibility(true);
		if (bCut && !Replacement->IsRegistered())
			Replacement->RegisterComponent();
	}

	if (bCut && OnCutStateChanged)
		OnCutStateChanged(IsCut(), IsCompletelyRemoved());
}

void UPhotoCuttableComponent::UndoPhotoCut()
{
	if (PhotoCutHistory.IsEmpty())
		return;

	auto Previous = std::move(PhotoCutHistory.Last());
	PhotoCutHistory.Pop();

	AActor* Owner = GetOwner();
	UStaticMeshComponent* TargetMesh = GetTargetMeshComponent();
	if (UStaticMeshComponent* ResultComp = PhotoResultComponent.Get())
	{
		DetachOwnedMeshFromComponent(ResultComp, PhotoResultMesh.get());
		if (Owner && ResultComp != TargetMesh)
			Owner->DestroyComponent(ResultComp);
	}
	DetachOwnedMeshFromComponent(TargetMesh, PhotoResultMesh.get());

	PhotoResultComponent = Previous->PreviousComponent;
	PhotoResultMesh = std::move(Previous->PreviousMesh);
	PhotoCutSolid = std::move(Previous->PreviousSolid);
	ActiveCutState = Previous->PreviousCutState;

	UStaticMeshComponent* Source = PhotoResultComponent.Get() ? PhotoResultComponent.Get() : TargetMesh;
	if (Source)
	{
		Source->SetVisibility(Previous->bSourceVisible);
		Source->GetBodyInstance().CopyBodyInstancePropertiesFrom(Previous->SourceCollision);
		Source->SetUseDefaultCollision(Previous->bSourceUsedDefaultCollision);
		Source->RecreatePhysicsState();
	}

	if (OnCutStateChanged)
		OnCutStateChanged(IsCut(), IsCompletelyRemoved());
}

void UPhotoCuttableComponent::DiscardOldestPhotoCut()
{
	if (PhotoCutHistory.IsEmpty())
		return;

	AActor* Owner = GetOwner();
	UStaticMeshComponent* TargetMesh = GetTargetMeshComponent();
	UStaticMeshComponent* OldComp = PhotoCutHistory[0]->PreviousComponent.Get();
	DetachOwnedMeshFromComponent(OldComp, PhotoCutHistory[0]->PreviousMesh.get());
	if (!OldComp && PhotoCutHistory[0]->PreviousMesh)
		DetachOwnedMeshFromComponent(TargetMesh, PhotoCutHistory[0]->PreviousMesh.get());
	if (Owner && OldComp && OldComp != TargetMesh)
		Owner->DestroyComponent(OldComp);
	PhotoCutHistory.RemoveAt(0);
}

bool UPhotoCuttableComponent::IsSurfaceCutActive() const
{
	return ActiveCutState == EPhotoActiveCutState::Surface;
}

bool UPhotoCuttableComponent::IsCompletelyRemoved() const
{
	return ActiveCutState == EPhotoActiveCutState::Removed;
}

void UPhotoCuttableComponent::SetPhotoPieceCaptureMetadata(const FPhotoPuzzlePiece& Piece)
{
	bPlacedPhotoPiece = true;
	bCanBeCaptured = Piece.bPhotoCaptureTarget;
}

bool UPhotoCuttableComponent::IsSimulatingPhysics() const
{
	const UStaticMeshComponent* ActiveMesh = GetMesh();
	return ActiveMesh && ActiveMesh->IsSimulatingPhysics();
}

bool UPhotoCuttableComponent::CanBeCut() const
{
	return bCanBeCut && PhotoProtection::CanOverwrite(GetOwner());
}

bool UPhotoCuttableComponent::IsCutBlockedByProtection() const
{
	return bCanBeCut && !PhotoProtection::CanOverwrite(GetOwner());
}

bool UPhotoCuttableComponent::CanBeCapturedAsPiece() const
{
	return (bCanBeCaptured || bPlacedPhotoPiece) && PhotoProtection::CanCapture(GetOwner());
}

namespace PhotoCuttable
{
	const UPhotoCuttableComponent* Find(const AActor* Actor)
	{
		return FindMutable(const_cast<AActor*>(Actor));
	}

	UPhotoCuttableComponent* FindMutable(AActor* Actor)
	{
		if (!Actor)
			return nullptr;
		for (UActorComponent* Component : Actor->GetComponents())
		{
			if (auto* Cuttable = Cast<UPhotoCuttableComponent>(Component))
				return Cuttable;
		}
		return nullptr;
	}

	bool CanCut(const AActor* Actor)
	{
		const UPhotoCuttableComponent* Cuttable = Find(Actor);
		return Cuttable && Cuttable->CanBeCut();
	}

	bool IsCutBlockedByProtection(const AActor* Actor)
	{
		const UPhotoCuttableComponent* Cuttable = Find(Actor);
		return Cuttable && Cuttable->IsCutBlockedByProtection();
	}

	ECaptureAction ResolveCaptureAction(const AActor* Actor)
	{
		if (!Actor || !PhotoProtection::CanCapture(Actor))
			return ECaptureAction::None;

		if (const UPhotoCuttableComponent* Cuttable = Find(Actor))
		{
			if (Cuttable->CanBeCapturedAsPiece())
				return ECaptureAction::ExtractPiece;
			if (const auto* StaticActor = Cast<AStaticMeshActor>(Actor);
				StaticActor && StaticActor->bPhotoCaptureTarget &&
				Cuttable->CutMode == EPhotoCutMode::SurfaceOnly &&
				!Cuttable->IsCompletelyRemoved() && !Cuttable->IsSurfaceCutActive())
				return ECaptureAction::CloneActor;
			return ECaptureAction::None;
		}

		if (const auto* StaticActor = Cast<AStaticMeshActor>(Actor))
			return StaticActor->bPhotoCaptureTarget ? ECaptureAction::CloneActor : ECaptureAction::None;

		return ECaptureAction::None;
	}

	bool CanCapturePiece(const AActor* Actor)
	{
		return ResolveCaptureAction(Actor) == ECaptureAction::ExtractPiece;
	}

	bool CanCloneActor(const AActor* Actor)
	{
		return ResolveCaptureAction(Actor) == ECaptureAction::CloneActor;
	}

	TUniquePtr<UStaticMesh> CreatePhotoMesh(UObject* Owner, FStaticMeshData Data,
		const TArray<UMaterial*>& Materials, int32 CutSlot)
	{
		TUniquePtr<FVertexBuffer> Vertices;
		TUniquePtr<FIndexBuffer> Indices;
		if (RenderCommand::IsInitialized())
		{
			Vertices = RenderCommand::CreateStaticVertexBuffer(Data.Vertices.GetData(),
				sizeof(FVertex) * static_cast<uint32>(Data.Vertices.Num()), sizeof(FVertex));
			Indices = RenderCommand::CreateStaticIndexBuffer(Data.Indices.GetData(), Data.Indices.Num());
			if (!Vertices || !Indices)
				return nullptr;
		}

		TUniquePtr<UStaticMesh> Mesh(NewObject<UStaticMesh>(Owner));
		if (!Mesh)
			return nullptr;
		Mesh->MeshData = std::move(Data);
		Mesh->VertexBuffer = std::move(Vertices);
		Mesh->IndexBuffer = std::move(Indices);
		Mesh->Materials = Materials;
		Mesh->Materials.SetNum(Mesh->MeshData.MaterialSlots.Num());
		UMaterial* FallbackMat = RenderCommand::IsInitialized()
			? UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial")
			: Cast<UMaterial>(UAssetManager::FindLoadedAsset("DefaultMaterial"));
		for (int32 Slot = 0; Slot < Mesh->Materials.Num(); ++Slot)
		{
			if (!Mesh->Materials[Slot])
				Mesh->Materials[Slot] = FallbackMat;
		}
		if (CutSlot != INDEX_NONE && CutSlot < Mesh->Materials.Num() && !Mesh->Materials.IsEmpty())
			Mesh->Materials[CutSlot] = Mesh->Materials[0];
		Mesh->RebuildRenderData();
		return Mesh;
	}
}
