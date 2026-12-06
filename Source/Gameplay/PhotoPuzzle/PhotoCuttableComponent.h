#pragma once

#include "Components/ActorComponent.h"
#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/Types.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Math/Frustum.h"
#include "Math/Transform.h"
#include "Math/Vector.h"
#include "Physics/BodyInstance.h"
#include "Render/StaticMeshClipping.h"
#include "Render/StaticMeshData.h"
#include "UObject/WeakObjectPtr.h"

#include <functional>
#include <memory>

#include "PhotoCuttableComponent.generated.h"

class AActor;
class UMaterial;
class UStaticMesh;
class UStaticMeshComponent;

UENUM()
enum class EPhotoCutMode : uint8
{
	Auto,
	SolidOnly,
	SurfaceOnly
};

struct FPhotoCutSubtractionResult
{
	EMeshSubtractResult Status = EMeshSubtractResult::Unchanged;
	std::shared_ptr<const FMeshCutSolid> RemainingSolid;
	FStaticMeshData RemainingMesh;
	int32 CutMaterialSlot = INDEX_NONE;
	bool bUsedSurfaceCut = false;
	FString FailureReason;
	int32 CellsBefore = 0;
	int32 CellsAfter = 0;
	double DecomposeMs = 0.0;
	double CellCutMs = 0.0;
	double BoundaryBuildMs = 0.0;
	bool bUsedRemnantRecut = false;
	bool bHadInitialSolidCache = false;
};

// 임의의 AStaticMeshActor에 부착해 사진 배치 시 절삭 대상 및 사진 촬영 시 조각 추출 대상으로 동작하게 하는 컴포넌트.
UCLASS()
class UPhotoCuttableComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UPhotoCuttableComponent();
	~UPhotoCuttableComponent() override;

	void BeginPlay() override;
	void EndPlay() override;

	void SetTargetMeshComponent(UStaticMeshComponent* InTargetMesh);
	UStaticMeshComponent* GetTargetMeshComponent() const;
	const UStaticMeshComponent* GetMesh() const;
	UStaticMeshComponent* GetMesh();
	FString GetAssetLabel() const;

	bool IntersectsPhotoVolume(const FFrustumPlanes& WorldVolume, bool* OutSolidInitFailed = nullptr,
		FString* OutFailureReason = nullptr) const;
	bool SubtractPhotoVolume(const FFrustumPlanes& WorldVolume, FPhotoCutSubtractionResult& OutResult) const;

	// 등록된 액터는 대상 메시와 같은 부모 아래 새 컴포넌트를 스테이징하고,
	// 미등록 deferred 스폰 루트(AStaticMeshActor)는 스폰 트랜스폼을 유지한 채 루트에 직접 스테이징한다.
	UStaticMeshComponent* StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform,
		const FBodyInstance* Settings = nullptr, const FMeshCutSolid* MovableSolid = nullptr);
	void CancelStagedPhotoMesh(UStaticMeshComponent* Staged);
	void CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
		std::shared_ptr<const FMeshCutSolid> Solid, bool bCut, bool bSurfaceCut = false);
	void UndoPhotoCut();
	void DiscardOldestPhotoCut();

	bool HasDebugPhotoCut() const { return DebugCutState.SourceMesh != nullptr; }
	const FMeshCutSolid* GetPhotoCutSolid() const { return PhotoCutSolid.get(); }
	bool IsCut() const { return ActiveCutState != EPhotoActiveCutState::Intact; }
	bool IsSurfaceCutActive() const;
	bool IsCompletelyRemoved() const;
	int32 GetPhotoCutHistoryCount() const { return PhotoCutHistory.Num(); }

	// 절삭(CommitPhotoMesh) 및 되감기(UndoPhotoCut)로 절삭 상태가 변했을 때 호출된다.
	std::function<void(bool /*bIsCut*/, bool /*bIsCompletelyRemoved*/)> OnCutStateChanged;
	bool IsPlacedPhotoPiece() const { return bPlacedPhotoPiece; }
	void SetPlacedPhotoPiece(bool bInPlaced) { bPlacedPhotoPiece = bInPlaced; }
	void SetPhotoPieceCaptureMetadata(const FPhotoPuzzlePiece& Piece);
	bool IsSimulatingPhysics() const;
	bool CanBeCut() const;
	bool IsCutBlockedByProtection() const;
	bool CanBeCapturedAsPiece() const;

	UPROPERTY(EditAnywhere)
	bool bCanBeCut = true;

	UPROPERTY(EditAnywhere)
	bool bCanBeCaptured = false;

	UPROPERTY(EditAnywhere)
	EPhotoCutMode CutMode = EPhotoCutMode::Auto;

	UPROPERTY(EditAnywhere)
	FName TargetMeshName;

	UPROPERTY(EditAnywhere)
	FVector DebugCutHalfExtent = FVector(0.0f, 0.0f, 0.0f);

	UPROPERTY(EditAnywhere)
	bool bDebugShowCavity = false;

private:
	enum class EPhotoActiveCutState : uint8
	{
		Intact,
		Solid,
		Surface,
		Removed
	};

	struct FPhotoCutState
	{
		std::shared_ptr<const FMeshCutSolid> PreviousSolid;
		TUniquePtr<UStaticMesh> PreviousMesh;
		TWeakObjectPtr<UStaticMeshComponent> PreviousComponent;
		EPhotoActiveCutState PreviousCutState = EPhotoActiveCutState::Intact;
		FBodyInstance SourceCollision;
		bool bSourceUsedDefaultCollision = false;
		bool bSourceVisible = false;
	};

	struct FResolvedCutPath
	{
		const UStaticMesh* StaticMesh = nullptr;
		FFrustumPlanes LocalVolume{};
		const FMeshCutSolid* CurrentSolid = nullptr;
		bool bUseSurface = false;
		bool bUnchanged = false;
		bool bFullyInside = false;
		bool bUsedRemnantRecut = false;
		bool bHadInitialSolidCache = false;
		double DecomposeMs = 0.0;
		EMeshSubtractResult ErrorStatus = EMeshSubtractResult::Unchanged;
		FString FailureReason;
	};

	bool ResolveCutPath(const FFrustumPlanes& WorldVolume, bool bCheckVisibilityAndBounds,
		FResolvedCutPath& OutPath) const;

	TWeakObjectPtr<UStaticMeshComponent> TargetMeshComponent;
	TWeakObjectPtr<UStaticMeshComponent> PhotoResultComponent;
	TUniquePtr<UStaticMesh> PhotoResultMesh;
	std::shared_ptr<const FMeshCutSolid> PhotoCutSolid;
	EPhotoActiveCutState ActiveCutState = EPhotoActiveCutState::Intact;
	TArray<TUniquePtr<FPhotoCutState>> PhotoCutHistory;
	bool bPlacedPhotoPiece = false;

	struct FDebugCutState
	{
		UStaticMesh* SourceMesh = nullptr;
		TWeakObjectPtr<UStaticMeshComponent> TargetMesh;
		FBodyInstance SourceCollision;
		bool bSourceUsedDefaultCollision = false;
		EComponentMobility SourceMeshMobility = EComponentMobility::Movable;
		bool bSourceVisible = true;
		TUniquePtr<UMaterial> ShellMaterial;
		TUniquePtr<UMaterial> CutMaterial;
		TUniquePtr<UStaticMesh> ResultMesh;
	};
	FDebugCutState DebugCutState;

	struct FPendingDeferredStage
	{
		TWeakObjectPtr<UStaticMeshComponent> Component;
		UStaticMesh* PreviousMesh = nullptr;
		FTransform PreviousTransform;
		EComponentMobility PreviousMobility = EComponentMobility::Static;
		bool bPreviousVisible = true;
		FBodyInstance PreviousCollision;
		bool bPreviousUsedDefaultCollision = false;

		void Reset()
		{
			Component.Reset();
			PreviousMesh = nullptr;
			PreviousTransform = FTransform::Identity;
			PreviousMobility = EComponentMobility::Static;
			bPreviousVisible = true;
			PreviousCollision.CopyBodyInstancePropertiesFrom(FBodyInstance());
			bPreviousUsedDefaultCollision = false;
		}
	};
	FPendingDeferredStage PendingDeferredStage;
};

namespace PhotoCuttable
{
	enum class ECaptureAction : uint8
	{
		None,
		ExtractPiece,
		CloneActor
	};

	const UPhotoCuttableComponent* Find(const AActor* Actor);
	UPhotoCuttableComponent* FindMutable(AActor* Actor);

	bool CanCut(const AActor* Actor);
	bool IsCutBlockedByProtection(const AActor* Actor);
	ECaptureAction ResolveCaptureAction(const AActor* Actor);
	bool CanCapturePiece(const AActor* Actor);
	bool CanCloneActor(const AActor* Actor);

	TUniquePtr<UStaticMesh> CreatePhotoMesh(UObject* Owner, FStaticMeshData Data,
		const TArray<UMaterial*>& Materials, int32 CutSlot = INDEX_NONE);
}
