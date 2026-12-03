#pragma once

#include "Components/PrimitiveComponent.h"
#include "LandscapeDataAccess.h"
#include "LandscapeHeightmap.h"
#include "LandscapeRender.h"
#include "LandscapeSplat.h"
#include "LandscapeComponent.generated.h"

UCLASS()
class ULandscapeComponent : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	ULandscapeComponent();
	~ULandscapeComponent() override;
	bool CanEditTransform() const override { return false; }
	using Super::Serialize;
	void Serialize(FStructuredArchive::FRecord Record) override;

	// 전체 원본에서 이 컴포넌트에 해당하는 영역을 복사한다.
	bool Initialize(const FLandscapeHeightfieldData& Source, int32 InSectionBaseX, int32 InSectionBaseY, int32 InComponentSizeQuads);
	// Rebuild derived CPU/physics data while retaining the serialized component and transform.
	bool RestoreHeightfield(const FLandscapeHeightfieldData& Source);

	// 청크 전용 런타임 충돌 설정
	UBodySetup* GetBodySetup() const override;

	void SetRenderResources(TSharedPtr<const FLandscapeSharedBuffers> InGrid, TSharedPtr<const FLandscapeHeightmapResource> InHeightmap);

	const TSharedPtr<const FLandscapeSharedBuffers>& GetSharedBuffers() const {	return SharedBuffers; }

	const TSharedPtr<const FLandscapeHeightmapResource>& GetHeightmapResource() const {	return HeightmapResource; }

	void SetSplatResources(TSharedPtr<const FLandscapeSplatResources> InSplat);
	const TSharedPtr<const FLandscapeSplatResources>& GetSplatResources() const { return SplatResources; }

	FPrimitiveSceneProxy* CreateSceneProxy() override;
	FBox CalcLocalBounds() const override { return LocalBounds; }
	bool LineTraceComponentForPickingLocal(const FRay& LocalRay, float& InOutT) override;

	int32 GetNumMaterials() const override { return 1; }
	UMaterial* GetMaterial(int32 SlotIndex) const override;
	void SetMaterial(int32 SlotIndex, UMaterial* InMaterial) override;

	void SetForcedLOD(int32 LOD)
	{
		ForcedLOD = std::max(-1, LOD);
		MarkRenderStateDirty();
	}

	int32 GetForcedLOD() const { return ForcedLOD; }

	int32 GetSectionBaseX() const { return SectionBaseX; }
	int32 GetSectionBaseY() const { return SectionBaseY; }
	int32 GetComponentSizeQuads() const { return ComponentSizeQuads; }

	const FLandscapeHeightfieldData& GetHeightfieldData() const	{ return Heightfield; }

private:
	int32 ForcedLOD = -1;
	int32 SectionBaseX = 0;
	int32 SectionBaseY = 0;
	int32 ComponentSizeQuads = 0;

	FLandscapeHeightfieldData Heightfield;
	FBox LocalBounds{FVector(0, 0, -1), FVector(0, 0, 1)};
	TSharedPtr<const FLandscapeSharedBuffers> SharedBuffers;
	TSharedPtr<const FLandscapeHeightmapResource> HeightmapResource;
	TSharedPtr<const FLandscapeSplatResources> SplatResources;
	UMaterial* LandscapeMaterial = nullptr;
	FString MaterialPath;

	mutable UBodySetup* LandscapeBodySetup = nullptr;
};
