#include "EnginePCH.h"
#include "PrimitiveSceneProxy.h"
#include "Components/PrimitiveComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Render/Mesh.h"
#include "Engine/Scene.h"

FPrimitiveSceneProxy::FPrimitiveSceneProxy(UPrimitiveComponent* InComponent)
    : Component(InComponent), bCastsShadow(InComponent->bCastShadow),
      bReceiveShadow(InComponent->bReceiveShadow), bReceivesDecals(InComponent->bReceivesDecals)
{
}

FPrimitiveSceneProxy::~FPrimitiveSceneProxy()
{
	if (Mesh)
		Mesh->UnregisterProxy(this);
}

// 복제 메시가 슬롯 재질과 별도로 유지하는 사진 스타일을 읽는다.
EMaterialRenderStyle FPrimitiveSceneProxy::GetPhotoRenderStyle() const
{
	if (const auto* StaticMesh = Cast<UStaticMeshComponent>(Component))
		return StaticMesh->PhotoRenderStyle;
	if (const auto* Particle = Cast<UParticleSystemComponent>(Component))
		return Particle->PhotoRenderStyle;
	return EMaterialRenderStyle::Default;
}

void FPrimitiveSceneProxy::OnMeshRenderDataChanged()
{
	if (Scene)
	{
		Scene->MarkRenderStateDirty(this);
		Scene->MarkDirty(this);
	}
}

void FPrimitiveSceneProxy::OnMeshDestroyed()
{
	Mesh = nullptr;
	RenderState.reset();
}

void FPrimitiveSceneProxy::UpdateCommonFlags()
{
	bVisible = Component->IsShown(false);
	bHiddenInGame = !Component->IsShown(true);
	bCastsShadow = Component->bCastShadow;
	bReceiveShadow = Component->bReceiveShadow;
	bReceivesDecals = Component->bReceivesDecals;
}

void FPrimitiveSceneProxy::GetDynamicMeshElements(FRenderQueue& Queue, const FViewContext& View)
{
	Component->SubmitToRenderQueue(Queue, View);
}

void FPrimitiveSceneProxy::UpdateTransform()
{
	LocalToWorld = Component->GetWorldMatrix();
	WorldToLocal = LocalToWorld.Inverse();
	Bounds = MakeWorldBounds(Mesh ? Mesh->GetRenderBounds().GetWorldAABB(LocalToWorld) : Component->CalcBounds());
}

void FPrimitiveSceneProxy::UpdateRenderState()
{
	UStaticMesh* PreviousMesh = Mesh;
	Mesh = nullptr;
	RenderState.reset();
	UpdateCommonFlags();
	UStaticMeshComponent* StaticMeshComponent = Cast<UStaticMeshComponent>(Component);
	if (StaticMeshComponent)
		Mesh = StaticMeshComponent->GetStaticMesh();
	if (Mesh != PreviousMesh)
	{
		if (PreviousMesh)
			PreviousMesh->UnregisterProxy(this);
		if (Mesh)
			Mesh->RegisterProxy(this);
		if (Scene)
			Scene->MarkDirty(this);
	}
	if (!Mesh)
		return;
	std::vector<UMaterial*> Materials;
	Materials.reserve(Mesh->MeshData.MaterialSlots.Num());
	for (uint32 Slot = 0; Slot < static_cast<uint32>(Mesh->MeshData.MaterialSlots.Num()); ++Slot)
		Materials.push_back(StaticMeshComponent->GetMaterial(Slot));
	RenderState = Mesh->GetRenderState(Materials);
}
