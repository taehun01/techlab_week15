#pragma once

#include "MeshComponent.h"
#include "Physics/BodyInstance.h"
#include "StaticMeshComponent.generated.h"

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

	virtual const FStaticMeshData* GetMeshData() const override { return StaticMesh ? &StaticMesh->GetMeshData() : nullptr; }

	// 메시가 바뀌면 슬롯 구성이 달라지므로 덮어쓰기를 비운다
	void SetStaticMesh(UStaticMesh* InStaticMesh);
	UStaticMesh* GetStaticMesh() const { return StaticMesh; }
	virtual UStaticMesh* GetRenderMesh() const override { return StaticMesh; }

	virtual int32 GetNumMaterials() const override;
	virtual FString GetMaterialSlotName(int32 SlotIndex) const override;
	virtual UMaterial* GetDefaultMaterial(int32 SlotIndex) const override;

	void SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext) override;

	bool IsEditorIcon() const { return bEditorIcon; }
	void SetEditorIcon(bool IsEditorIcon) { bEditorIcon = IsEditorIcon; }
	bool CanEverAffectNavigation() const { return bCanEverAffectNavigation; }

	// 사진 촬영 설정 (Gameplay/PhotoCapture)
	// [Camera] 끄면 사진에 담기지 않는다. 플레이어·카메라·손·UI 같은 것
	UPROPERTY(EditAnywhere)
	bool bPhotoCapture = true;
	// [Slice] 끄면 사진 테두리에 걸쳐도 잘리지 않는다. 배터리 같은 퍼즐 물체. 중심이 사진 안이면 통째로 담는다
	UPROPERTY(EditAnywhere)
	bool bPhotoSlice = true;

private:
	UPROPERTY(EditAnywhere)
	UStaticMesh* StaticMesh = nullptr;
	UPROPERTY(EditAnywhere)
	bool bCanEverAffectNavigation = true;
	// 조명 Icon Debug arrow용
	bool bEditorIcon = false;
};
