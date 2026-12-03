#include "EnginePCH.h"
#include "LandscapeComponent.h"
#include "LandscapeProxy.h"
#include "Components/SceneComponent.h"
#include "UObject/Casts.h"
#include "LandscapeComponentSceneProxy.h"
#include "LandscapePicking.h"
#include "Asset/AssetManager.h"
#include "Physics/BodySetup.h"
#include "Render/Material.h"

ULandscapeComponent::ULandscapeComponent()
{
	Mobility = EComponentMobility::Static;
	BodyInstance.bSimulatePhysics = false;
	BodyInstance.SetCollisionProfileName(FName("BlockAll"));
}

ULandscapeComponent::~ULandscapeComponent()
{
	DestroyPhysicsState();
	delete LandscapeBodySetup;
}

bool ULandscapeComponent::LineTraceComponentForPickingLocal(const FRay& LocalRay, float& InOutT)
{
	return LandscapePicking::TraceHeightfieldLocal(Heightfield, LocalBounds, LocalRay, InOutT);
}


bool ULandscapeComponent::Initialize(const FLandscapeHeightfieldData& Source, int32 InSectionBaseX, int32 InSectionBaseY, int32 InComponentSizeQuads)
{
	ALandscapeProxy* LandscapeProxy = Cast<ALandscapeProxy>(GetOwner());

	if (!LandscapeProxy)
	{
		return false;
	}

	USceneComponent* LandscapeRoot = LandscapeProxy->GetRootComponent();

	if (!LandscapeRoot)
	{
		return false;
	}

	// 같은 컴포넌트의 중복 초기화를 막는다.
	if (LandscapeProxy->LandscapeComponents.Contains(this))
	{
		return false;
	}

	if (!Source.IsValid() || InSectionBaseX < 0 || InSectionBaseY < 0 || InComponentSizeQuads < 1)
	{
		return false;
	}

	// 마지막 정점까지 원본 범위 안에 있어야 한다.
	if (int64(InSectionBaseX) + InComponentSizeQuads >= Source.SizeX || int64(InSectionBaseY) + InComponentSizeQuads >= Source.SizeY)
	{
		return false;
	}

	SectionBaseX = InSectionBaseX;
	SectionBaseY = InSectionBaseY;
	ComponentSizeQuads = InComponentSizeQuads;
	if (!RestoreHeightfield(Source))
		return false;

	SetupAttachment(LandscapeRoot, EAttachmentRule::KeepRelative);
	SetRelativeLocation(FVector(float(SectionBaseX), float(SectionBaseY), 0.0f));
	LandscapeProxy->LandscapeComponents.Add(this);
	return true;
}

bool ULandscapeComponent::RestoreHeightfield(const FLandscapeHeightfieldData& Source)
{
	if (!Source.IsValid() || SectionBaseX < 0 || SectionBaseY < 0 || ComponentSizeQuads < 1 ||
	    int64(SectionBaseX) + ComponentSizeQuads >= Source.SizeX ||
	    int64(SectionBaseY) + ComponentSizeQuads >= Source.SizeY)
		return false;

	DestroyPhysicsState();
	delete LandscapeBodySetup;
	LandscapeBodySetup = nullptr;

	const int32 NumVertices = ComponentSizeQuads + 1;

	Heightfield.SizeX = NumVertices;
	Heightfield.SizeY = NumVertices;
	Heightfield.Heights.SetNum(NumVertices * NumVertices);

	for (int32 LocalY = 0; LocalY < NumVertices; ++LocalY)
	{
		for (int32 LocalX = 0; LocalX < NumVertices; ++LocalX)
		{
			const int32 SourceX = SectionBaseX + LocalX;
			const int32 SourceY = SectionBaseY + LocalY;
			
			Heightfield.Heights[LocalY * NumVertices + LocalX] = Source.GetRawHeight(SourceX, SourceY);
		}
	}

	float MinHeight = FLT_MAX, MaxHeight = -FLT_MAX;
	for (uint16 Height : Heightfield.Heights)
	{
		const float Z = LandscapeDataAccess::GetLocalHeight(Height);
		MinHeight = std::min(MinHeight, Z);
		MaxHeight = std::max(MaxHeight, Z);
	}
	if (MinHeight == MaxHeight)
	{
		MinHeight -= 1.0f;
		MaxHeight += 1.0f;
	}
	LocalBounds = FBox{FVector(0, 0, MinHeight), FVector(float(ComponentSizeQuads), float(ComponentSizeQuads), MaxHeight)};
	MarkTransformDirty();
	CreatePhysicsState();

	return true;
}

void ULandscapeComponent::Serialize(FStructuredArchive::FRecord Record)
{
	Super::Serialize(Record);
	FArchive& Ar = Record.GetUnderlyingArchive();
	auto Slot = Record.TryEnterField("LandscapeComponent", Ar.IsSaving());
	if (!Slot) return;
	auto Data = Slot.GetValue().EnterRecord();
	Data << SA_VALUE("SectionBaseX", SectionBaseX) << SA_VALUE("SectionBaseY", SectionBaseY);
	Data << SA_VALUE("ComponentSizeQuads", ComponentSizeQuads) << SA_VALUE("ForcedLOD", ForcedLOD);
	Data << SA_VALUE("Material", MaterialPath);
	if (Ar.IsLoading())
	{
		LandscapeMaterial = MaterialPath.empty() ? nullptr : UAssetManager::GetAssetByPath<UMaterial>(MaterialPath);
		ForcedLOD = std::max(-1, ForcedLOD);
	}
}

UBodySetup* ULandscapeComponent::GetBodySetup() const
{
	if (!Heightfield.IsValid())
	{
		return nullptr;
	}
	if (!LandscapeBodySetup)
	{
		LandscapeBodySetup = NewObject<UBodySetup>(const_cast<ULandscapeComponent*>(this));
		if (LandscapeBodySetup)
		{
			LandscapeBodySetup->HeightfieldData = &Heightfield;
		}
	}

	return LandscapeBodySetup;
}

void ULandscapeComponent::SetRenderResources(TSharedPtr<const FLandscapeSharedBuffers> InGrid, TSharedPtr<const FLandscapeHeightmapResource> InHeightmap)
{
	SharedBuffers = std::move(InGrid);
	HeightmapResource = std::move(InHeightmap);
	// Disk loading can register the component before its heightmap has been restored.
	if (IsRegistered() && !GetSceneProxy() && SharedBuffers && HeightmapResource)
	{
		DestroyRenderState();
		CreateRenderState();
	}
	MarkRenderStateDirty();
}

void ULandscapeComponent::SetSplatResources(TSharedPtr<const FLandscapeSplatResources> InSplat)
{
	SplatResources = std::move(InSplat);
	MarkRenderStateDirty();
}

FPrimitiveSceneProxy* ULandscapeComponent::CreateSceneProxy()
{
	return SharedBuffers && HeightmapResource ? new FLandscapeComponentSceneProxy(this) : nullptr;
}

UMaterial* ULandscapeComponent::GetMaterial(int32 SlotIndex) const
{
	return SlotIndex == 0 ? (LandscapeMaterial ? LandscapeMaterial : UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial")) : nullptr;
}

void ULandscapeComponent::SetMaterial(int32 SlotIndex, UMaterial* InMaterial)
{
	if (SlotIndex == 0)
	{
		LandscapeMaterial = InMaterial;
		MaterialPath = InMaterial ? InMaterial->GetPath() : FString();
		MarkRenderStateDirty();
	}
}

FLandscapeComponentDataInterface::FLandscapeComponentDataInterface(const ULandscapeComponent& InComponent) : Component(InComponent)
{
}

uint16 FLandscapeComponentDataInterface::GetHeight(int32 LocalX, int32 LocalY) const
{
	return Component.GetHeightfieldData().GetRawHeight(LocalX, LocalY);
}

float FLandscapeComponentDataInterface::GetLocalHeight(int32 LocalX, int32 LocalY) const
{
	return LandscapeDataAccess::GetLocalHeight(GetHeight(LocalX, LocalY));
}

FVector FLandscapeComponentDataInterface::GetLocalVertex(int32 LocalX, int32 LocalY) const
{
	return FVector(float(LocalX), float(LocalY), GetLocalHeight(LocalX, LocalY));
}

FVector FLandscapeComponentDataInterface::GetWorldVertex(int32 LocalX, int32 LocalY) const
{
	return Component.GetWorldMatrix().TransformPosition(GetLocalVertex(LocalX, LocalY));
}


