#pragma once

#include "MeshComponent.h"
#include "Physics/BodyInstance.h"
#include "UObject/WeakObjectPtr.h"
#include "StaticMeshComponent.generated.h"

class UTexture2D;

UCLASS()
class UStaticMeshComponent : public UMeshComponent
{
	GENERATED_BODY()

public:
	UStaticMeshComponent();
	virtual ~UStaticMeshComponent();

	virtual void TickComponent(float DeltaTime);
	virtual void PostEditChangeProperty(const FProperty& Property) override;
	virtual UBodySetup* GetBodySetup() const override;
	virtual FBox CalcLocalBounds() const override;

	virtual const FStaticMeshData* GetMeshData() const override { return StaticMesh ? &StaticMesh->GetMeshData() : nullptr; }

	// 메시가 바뀌면 슬롯 구성이 달라지므로 덮어쓰기를 비운다
	void SetStaticMesh(UStaticMesh* InStaticMesh);
	bool TrySetStaticMeshWithCollision(UStaticMesh* InStaticMesh, const FName& CollisionProfile);
	bool PrepareStaticMeshCollision(UStaticMesh& InStaticMesh, const FName& CollisionProfile);
	bool PrepareStaticMeshCollision(UStaticMesh& InStaticMesh, const FBodyInstance& Settings);
	bool PrepareConvexCollision(TArray<TArray<FVector>> Hulls, const FBodyInstance& Settings);
	UStaticMesh* GetStaticMesh() const { return StaticMesh; }
	virtual UStaticMesh* GetRenderMesh() const override { return StaticMesh; }

	virtual int32 GetNumMaterials() const override;
	virtual FString GetMaterialSlotName(int32 SlotIndex) const override;
	virtual UMaterial* GetDefaultMaterial(int32 SlotIndex) const override;

	void SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext) override;

	bool IsEditorIcon() const { return bEditorIcon; }
	void SetEditorIcon(bool IsEditorIcon) { bEditorIcon = IsEditorIcon; }
	bool CanEverAffectNavigation() const { return bCanEverAffectNavigation; }
	bool UsesTriangleMeshCollision() const { return bUseTriangleMeshCollision; }
	void SetUseTriangleMeshCollision(bool bInUse);

	// 배치 사진의 깊이 텍스처는 실제로 그리는 컴포넌트가 소유한다.
	TSharedPtr<UTexture2D> FrozenPhotoShadowMap;
	EMaterialRenderStyle PhotoRenderStyle = EMaterialRenderStyle::Default;

protected:
	virtual FTransform GetPhysicsBodyTransform() const override;
	virtual bool BakesScaleIntoBodySetup() const override { return !ConvexCollisionHulls.IsEmpty(); }

private:
	void RefreshMeshRenderState();
	void UpdateConvexBodySetup(UBodySetup& Setup) const;
	bool PrepareDetachedCollision(UStaticMesh* TargetMesh, const FName* ProfileName,
		const FBodyInstance* Settings, TArray<TArray<FVector>>* Hulls, bool bAllowNoCollision);
	UPROPERTY(EditAnywhere)
	UStaticMesh* StaticMesh = nullptr;
	UPROPERTY(EditAnywhere)
	bool bCanEverAffectNavigation = true;
	UPROPERTY(EditAnywhere)
	bool bUseTriangleMeshCollision = false;
	// 조명 Icon Debug arrow용
	bool bEditorIcon = false;
	TArray<TArray<FVector>> ConvexCollisionHulls;
	mutable TWeakObjectPtr<UBodySetup> ConvexBodySetup;
};
