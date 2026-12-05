#include "EnginePCH.h"
#include "StaticMeshComponent.h"
#include "Asset/AssetManager.h"
#include "Render/RenderCommand.h"
#include "Physics/BodySetup.h"

#include "Engine/PrimitiveSceneProxy.h"

// StaticMesh 컴포넌트를 초기화한다.
UStaticMeshComponent::UStaticMeshComponent()
{
	StaticMesh = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");
}

UStaticMeshComponent::~UStaticMeshComponent()
{
	DestroyPhysicsState();
	BodyInstance.TermBody();
	if (UBodySetup* Setup = ConvexBodySetup.Get())
		delete Setup;
}
UBodySetup* UStaticMeshComponent::GetBodySetup() const
{
	if (bEditorIcon)
		return nullptr;
	if (!ConvexCollisionHulls.IsEmpty())
	{
		UBodySetup* Setup = ConvexBodySetup.Get();
		if (!Setup)
		{
			Setup = NewObject<UBodySetup>(const_cast<UStaticMeshComponent*>(this));
			ConvexBodySetup = Setup;
		}
		if (!Setup)
			return nullptr;
		UpdateConvexBodySetup(*Setup);
		return Setup;
	}
	if (!StaticMesh)
		return nullptr;
	if (bUseTriangleMeshCollision && GetMobility() == EComponentMobility::Static)
		return StaticMesh->GetTriangleMeshBodySetup();
	return StaticMesh->GetBodySetup();
}

void UStaticMeshComponent::UpdateConvexBodySetup(UBodySetup& Setup) const
{
	Setup.AggGeom.EmptyElements();
	const FVector Scale = GetWorldScale3D();
	for (const auto& Hull : ConvexCollisionHulls)
	{
		FKConvexElem& Elem = Setup.AggGeom.ConvexElems.Emplace_GetRef();
		for (const FVector& Point : Hull)
			Elem.VertexData.Add(Point * Scale);
	}
}

FBox UStaticMeshComponent::CalcLocalBounds() const
{
	if (!ConvexCollisionHulls.IsEmpty())
	{
		const FVector& First = ConvexCollisionHulls[0][0];
		FBox Bounds{First, First};
		for (const auto& Hull : ConvexCollisionHulls)
			for (const FVector& Point : Hull)
				Bounds.Expand({Point, Point});
		return Bounds;
	}
	return Super::CalcLocalBounds();
}

FTransform UStaticMeshComponent::GetPhysicsBodyTransform() const
{
	if (!ConvexCollisionHulls.IsEmpty())
		return FTransform(GetWorldRotation().Quaternion(), GetWorldLocation());
	return Super::GetPhysicsBodyTransform();
}

void UStaticMeshComponent::SetUseTriangleMeshCollision(bool bInUse)
{
	if (bUseTriangleMeshCollision == bInUse)
		return;
	bUseTriangleMeshCollision = bInUse;
	RecreatePhysicsState();
}

void UStaticMeshComponent::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);
	if (Property.Name == "StaticMesh")
	{
		MarkRenderStateDirty();
		RecreatePhysicsState();
	}
	else if (Property.Name == "bUseTriangleMeshCollision")
	{
		RecreatePhysicsState();
	}
}

// 부모 컴포넌트의 프레임 갱신을 호출한다.
void UStaticMeshComponent::TickComponent(float DeltaTime)
{
	Super::TickComponent(DeltaTime);
}

void UStaticMeshComponent::SetStaticMesh(UStaticMesh* InStaticMesh)
{
	if (StaticMesh == InStaticMesh)
		return;

	StaticMesh = InStaticMesh;
	ApplyDefaultCollision();
	RefreshMeshRenderState();
	RecreatePhysicsState();
}

bool UStaticMeshComponent::TrySetStaticMeshWithCollision(UStaticMesh* InStaticMesh, const FName& CollisionProfile)
{
	// RecreatePhysicsState retains an existing body if building its replacement fails.
	UBodySetup* Setup = InStaticMesh && !bEditorIcon ? InStaticMesh->GetBodySetup() : nullptr;
	if (!Setup || !Setup->HasCollisionGeometry())
		return false;

	FBodyInstance PreviousSettings;
	PreviousSettings.CopyBodyInstancePropertiesFrom(BodyInstance);
	if (!BodyInstance.SetCollisionProfileName(CollisionProfile))
		return false;

	UStaticMesh* PreviousMesh = StaticMesh;
	const bool bPreviousDefaultCollision = bUseDefaultCollision;
	TArray<TArray<FVector>> PreviousHulls = std::move(ConvexCollisionHulls);
	ConvexCollisionHulls.Reset();
	StaticMesh = InStaticMesh;
	bUseDefaultCollision = false;
	if (!ShouldCreatePhysicsState() || !RecreatePhysicsState())
	{
		StaticMesh = PreviousMesh;
		bUseDefaultCollision = bPreviousDefaultCollision;
		ConvexCollisionHulls = std::move(PreviousHulls);
		BodyInstance.CopyBodyInstancePropertiesFrom(PreviousSettings);
		return false;
	}

	RefreshMeshRenderState();
	return true;
}

bool UStaticMeshComponent::PrepareStaticMeshCollision(UStaticMesh& InStaticMesh, const FName& CollisionProfile)
{
	if (IsRegistered() || BodyInstance.IsValidBodyInstance() || !BodyInstance.SetCollisionProfileName(CollisionProfile))
		return false;
	TArray<TArray<FVector>> PreviousHulls = std::move(ConvexCollisionHulls);
	ConvexCollisionHulls.Reset();
	bUseDefaultCollision = false;
	SetStaticMesh(&InStaticMesh);
	if (PrepareDetachedPhysicsState())
		return true;
	ConvexCollisionHulls = std::move(PreviousHulls);
	return false;
}

bool UStaticMeshComponent::PrepareStaticMeshCollision(UStaticMesh& InStaticMesh, const FBodyInstance& Settings)
{
	if (IsRegistered() || BodyInstance.IsValidBodyInstance())
		return false;
	TArray<TArray<FVector>> PreviousHulls = std::move(ConvexCollisionHulls);
	ConvexCollisionHulls.Reset();
	BodyInstance.CopyBodyInstancePropertiesFrom(Settings);
	bUseDefaultCollision = false;
	SetStaticMesh(&InStaticMesh);
	if (BodyInstance.CollisionEnabled == ECollisionEnabled::NoCollision || PrepareDetachedPhysicsState())
		return true;
	ConvexCollisionHulls = std::move(PreviousHulls);
	return false;
}

bool UStaticMeshComponent::PrepareConvexCollision(TArray<TArray<FVector>> Hulls, const FBodyInstance& Settings)
{
	if (IsRegistered() || BodyInstance.IsValidBodyInstance() || Hulls.IsEmpty())
		return false;
	for (const auto& Hull : Hulls)
		if (Hull.Num() < 4)
			return false;

	TArray<TArray<FVector>> PreviousHulls = std::move(ConvexCollisionHulls);
	const bool bPreviousDefaultCollision = bUseDefaultCollision;
	FBodyInstance PreviousSettings;
	PreviousSettings.CopyBodyInstancePropertiesFrom(BodyInstance);

	ConvexCollisionHulls = std::move(Hulls);
	bUseDefaultCollision = false;
	BodyInstance.CopyBodyInstancePropertiesFrom(Settings);
	if (BodyInstance.CollisionEnabled == ECollisionEnabled::NoCollision || PrepareDetachedPhysicsState())
		return true;

	ConvexCollisionHulls = std::move(PreviousHulls);
	bUseDefaultCollision = bPreviousDefaultCollision;
	BodyInstance.CopyBodyInstancePropertiesFrom(PreviousSettings);
	if (UBodySetup* Setup = ConvexBodySetup.Get())
	{
		if (ConvexCollisionHulls.IsEmpty())
			Setup->AggGeom.EmptyElements();
		else
			UpdateConvexBodySetup(*Setup);
	}
	return false;
}

void UStaticMeshComponent::RefreshMeshRenderState()
{
	ClearOverrideMaterials();
	MarkRenderStateDirty();
	OnTransformDirty();
}

int32 UStaticMeshComponent::GetNumMaterials() const
{
	return StaticMesh ? static_cast<int32>(StaticMesh->GetMeshData().MaterialSlots.Num()) : 0;
}

FString UStaticMeshComponent::GetMaterialSlotName(int32 SlotIndex) const
{
	if (!StaticMesh || SlotIndex < 0 || SlotIndex >= GetNumMaterials())
		return FString();
	return StaticMesh->GetMeshData().MaterialSlots[SlotIndex].Name;
}

UMaterial* UStaticMeshComponent::GetDefaultMaterial(int32 SlotIndex) const
{
	return StaticMesh ? StaticMesh->GetMaterial(static_cast<uint32>(SlotIndex)) : nullptr;
}

void UStaticMeshComponent::SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext)
{
	if (!StaticMesh)
		return;

	const FPrimitiveSceneProxy* Proxy = GetSceneProxy();
	if (!Proxy)
		return;

	const FMeshRenderState* State = Proxy->GetRenderState();
	if (!State)
		return;

	for (int32 i = 0; i < State->Sections.Num(); ++i)
	{
		const FCachedMeshSection& Section = State->Sections[i];
		FRenderPacket& Packet = RenderQueue.AddDefaulted_GetRef();
		Packet.Proxy = Proxy;
		Packet.Mesh = StaticMesh;
		Packet.Material = Section.Material;
		Packet.StartIndex = Section.StartIndex;
		Packet.IndexCount = Section.IndexCount;
	}
}
/*
// Section별 Material·Texture와 인덱스 범위를 보존해 패킷을 제출한다.
void UStaticMeshComponent::SubmitToRenderQueue(TQueue<FRenderPacket>& RenderQueue)
{
    if (!StaticMesh)
        return;

    const FStaticMeshData& MeshData = StaticMesh->GetMeshData();

    for (const FStaticMeshSection& Section : MeshData.Sections)
    {
        // 슬롯마다 덮어쓰기가 있으면 그것, 없으면 메시(OBJ/MTL)의 기본 머티리얼
        UMaterial* SectionMaterial = GetMaterial(static_cast<int32>(Section.MaterialSlotIndex));
        if (!SectionMaterial)
            continue;

        FRenderPacket rp;
        rp.mesh = StaticMesh;
        rp.model = GetWorldMatrix();
        rp.StartIndex = Section.StartIndex;
        rp.IndexCount = Section.IndexCount;
        rp.material = SectionMaterial;

        RenderQueue.Enqueue(rp);
    }
}
*/
