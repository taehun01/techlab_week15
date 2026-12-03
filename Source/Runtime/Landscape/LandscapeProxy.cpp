#include "EnginePCH.h"
#include "LandscapeProxy.h"
#include "LandscapeSplat.h"

#include "LandscapeComponent.h"
#include "Components/SceneComponent.h"
#include "Render/RenderDevice.h"
#include "Asset/AssetManager.h"
#include "Render/Material.h"

bool ALandscapeProxy::Initialize(const FLandscapeHeightfieldData& InHeightfield, int32 InComponentSizeQuads)
{
	return Initialize(InHeightfield, FLandscapeGridConfig{InComponentSizeQuads, 1});
}

bool ALandscapeProxy::Initialize(const FLandscapeHeightfieldData& InHeightfield, const FLandscapeGridConfig& Config)
{
	if (!ValidateSize(InHeightfield.SizeX, InHeightfield.SizeY, Config))
		return false;
	const int32 InComponentSizeQuads = Config.GetComponentSizeQuads();
	if (!InHeightfield.IsValid() || InComponentSizeQuads <= 0)
	{
		return false;
	}

	// 언리얼 Import처럼 빈 지형에 최초 생성하는 경우만 지원한다.
	if (!LandscapeComponents.IsEmpty())
	{
		return false;
	}

	// 정상 객체 생성 완료 후 호출해야 한다.
	if (!GetRootComponent())
	{
		return false;
	}

	TSharedPtr<const FLandscapeSharedBuffers> Grid;
	TSharedPtr<const FLandscapeHeightmapResource> Heightmap;
	if (FRenderDevice* Device = FRenderDevice::Get())
	{
		Grid = Device->GetLandscapeSharedBufferCache().GetOrCreate(Config);
		Heightmap = FLandscapeHeightmapResource::Create(Device->GetDevice(), InHeightfield, Config);
		if (!Grid || !Heightmap)
			return false;
	}

	const int32 NumQuadsX = InHeightfield.SizeX - 1;
	const int32 NumQuadsY = InHeightfield.SizeY - 1;

	if (NumQuadsX % InComponentSizeQuads != 0 || NumQuadsY % InComponentSizeQuads != 0)
	{
		return false;
	}

	const int32 NumComponentsX = NumQuadsX / InComponentSizeQuads;

	const int32 NumComponentsY = NumQuadsY / InComponentSizeQuads;

	TArray<ULandscapeComponent*> NewComponents;
	NewComponents.Reserve(NumComponentsX * NumComponentsY);

	LandscapeComponents.Reserve(NumComponentsX * NumComponentsY);

	auto CleanupNewComponents = [&]()
	{
		for (ULandscapeComponent* Component : NewComponents)
		{
			// 성공한 청크는 Initialize 안에서 지형 목록에 추가
			LandscapeComponents.Remove(Component);

			// 액터 소유 목록에서 제거하고 객체도 삭제
			DestroyComponent(Component);
		}

		NewComponents.Reset();
	};

	for (int32 Y = 0; Y < NumComponentsY; ++Y)
	{
		for (int32 X = 0; X < NumComponentsX; ++X)
		{
			const int32 BaseX = X * InComponentSizeQuads;
			const int32 BaseY = Y * InComponentSizeQuads;

			ULandscapeComponent* Component = NewObject<ULandscapeComponent>(this, MakeUniqueObjectName(this, ULandscapeComponent::StaticClass()));

			if (!Component)
			{
				CleanupNewComponents();
				return false;
			}

			// 액터 소유 관계를 연결
			Component->SetOwner(this);
			Components.Add(Component);

			// 초기화가 실패한 컴포넌트도 정리 대상에 포함
			NewComponents.Add(Component);

			Component->SetMobility(EComponentMobility::Static);

			// 내부에서 높이 복사, 루트 연결, 지형 목록 추가
			if (!Component->Initialize(InHeightfield, BaseX, BaseY, InComponentSizeQuads))
			{
				CleanupNewComponents();
				return false;
			}
			Component->SetRenderResources(Grid, Heightmap);
			Component->SetMaterial(0, MaterialPath.empty() ? nullptr : UAssetManager::GetAssetByPath<UMaterial>(MaterialPath));
		}
	}

	// 모든 청크의 초기화가 성공한 뒤 전체 지형 데이터를 확정한다.
	Heightfield = InHeightfield;
	ComponentSizeQuads = InComponentSizeQuads;
	GridConfig = Config;
	
	UpdateSplatResources();

	// 완성된 청크들을 월드에 등록
	RegisterAllComponents();

	return true;
}


bool ALandscapeProxy::ValidateSize(int32 X, int32 Y, const FLandscapeGridConfig& Config)
{
	if (!Config.IsSupported() || X < 2 || Y < 2 || int64(X) * Y > MaxSamples ||
	    X > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || Y > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
		return false;
	const int32 Q = Config.GetComponentSizeQuads();
	return (X - 1) % Q == 0 && (Y - 1) % Q == 0 && int64((X - 1) / Q) * ((Y - 1) / Q) <= MaxComponents;
}

void ALandscapeProxy::SetLandscapeMaterial(UMaterial* Material)
{
	MaterialPath = Material ? Material->GetPath() : FString();
	for (auto* Component : LandscapeComponents) Component->SetMaterial(0, Material);
}

void ALandscapeProxy::RemoveOwnedComponent(UActorComponent* Component)
{
	if (auto* LandscapeComponent = Cast<ULandscapeComponent>(Component))
		LandscapeComponents.Remove(LandscapeComponent);
	Super::RemoveOwnedComponent(Component);
}

void ALandscapeProxy::RegisterAllComponents()
{
	if (bPendingResourceRestore)
	{
		bPendingResourceRestore = false;
		if (!RestoreComponents())
		{
			KRS_LOG(Error, "Landscape: could not restore components for {}", GetName());
			return;
		}
	}
	Super::RegisterAllComponents();
}

bool ALandscapeProxy::RestoreComponents()
{
	LandscapeComponents.Reset();
	ComponentSizeQuads = GridConfig.GetComponentSizeQuads();
	if (!Heightfield.IsValid() || !ValidateSize(Heightfield.SizeX, Heightfield.SizeY, GridConfig))
		return false;
	for (auto* Owned : Components)
		if (auto* Component = Cast<ULandscapeComponent>(Owned))
			LandscapeComponents.Add(Component);

	// Version 1 omitted generated components. Migrate those files once on load.
	if (LandscapeComponents.IsEmpty() && bLoadLegacyComponents)
	{
		bLoadLegacyComponents = false;
		const FLandscapeHeightfieldData Source = Heightfield;
		return Initialize(Source, GridConfig);
	}
	bLoadLegacyComponents = false;
	const int32 ExpectedCount = ((Heightfield.SizeX - 1) / ComponentSizeQuads) * ((Heightfield.SizeY - 1) / ComponentSizeQuads);
	if (LandscapeComponents.Num() != ExpectedCount)
		return false;
	for (int32 I = 0; I < LandscapeComponents.Num(); ++I)
	{
		auto* Component = LandscapeComponents[I];
		if (Component->GetOwner() != this || Component->GetAttachParent() != GetRootComponent() ||
		    Component->GetComponentSizeQuads() != ComponentSizeQuads ||
		    Component->GetSectionBaseX() % ComponentSizeQuads != 0 || Component->GetSectionBaseY() % ComponentSizeQuads != 0)
			return false;
		for (int32 J = 0; J < I; ++J)
			if (LandscapeComponents[J]->GetSectionBaseX() == Component->GetSectionBaseX() &&
			    LandscapeComponents[J]->GetSectionBaseY() == Component->GetSectionBaseY())
				return false;
		if (!Component->RestoreHeightfield(Heightfield))
			return false;
	}
	TSharedPtr<const FLandscapeSharedBuffers> Grid;
	TSharedPtr<const FLandscapeHeightmapResource> Heightmap;
	if (auto* Device = FRenderDevice::Get())
	{
		Grid = Device->GetLandscapeSharedBufferCache().GetOrCreate(GridConfig);
		Heightmap = FLandscapeHeightmapResource::Create(Device->GetDevice(), Heightfield, GridConfig);
		if (!Grid || !Heightmap) return false;
	}
	for (auto* Component : LandscapeComponents)
		Component->SetRenderResources(Grid, Heightmap);
	
	UpdateSplatResources();
	
	return true;
}

void ALandscapeProxy::UpdateSplatResources()
{
	if (LandscapeComponents.IsEmpty() || !FRenderDevice::Get())
		return;

	FLandscapeSplatDesc Desc;
	Desc.SplatMap = SplatMap;
	Desc.Materials = {Layer0, Layer1, Layer2, Layer3};
	Desc.TileSize = TileSize;
	Desc.bFlipSplatV = bFlipSplatV;

	const TSharedPtr<const FLandscapeSplatResources> Resources = FLandscapeSplatResources::Create(Desc);
	if (!Resources)
	{
		KRS_LOG(Error, "Landscape: failed to create splat resources for {}", GetName());
		return;
	}

	// 새로 만든 리소스를 하위 컴포넌트에 적용
	for (ULandscapeComponent* Component : LandscapeComponents)
		Component->SetSplatResources(Resources);
}

void ALandscapeProxy::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);
	UpdateSplatResources();
}

void ALandscapeProxy::Serialize(FStructuredArchive::FRecord Record)
{
	FArchive& Ar = Record.GetUnderlyingArchive();
	if (Ar.IsLoading())
	{
		LandscapeComponents.Reset();
		bPendingResourceRestore = false;
	}
	Super::Serialize(Record);
	// Optional for levels written before Landscape persistence was introduced.
	auto Slot = Record.TryEnterField("Landscape", Ar.IsSaving());
	if (!Slot) return;
	auto Data = Slot.GetValue().EnterRecord();
	int32 Version = 2;
	Data << SA_VALUE("Version", Version);
	Data << SA_VALUE("SizeX", Heightfield.SizeX) << SA_VALUE("SizeY", Heightfield.SizeY);
	Data << SA_VALUE("SubsectionSizeQuads", GridConfig.SubsectionSizeQuads) << SA_VALUE("NumSubsections", GridConfig.NumSubsections);
	Data << SA_VALUE("Material", MaterialPath);
	// Fixed-width hex preserves uint16 samples, is endian-independent and avoids JSON number arrays.
	FString Encoded;
	if (Ar.IsSaving())
	{
		static constexpr char Digits[] = "0123456789abcdef";
		Encoded.reserve(size_t(Heightfield.Heights.Num()) * 4);
		for (uint16 H : Heightfield.Heights)
			for (int Shift = 12; Shift >= 0; Shift -= 4) Encoded.push_back(Digits[(H >> Shift) & 15]);
	}
	Data << SA_VALUE("HeightsHex", Encoded);
	if (Ar.IsLoading())
	{
		if ((Version != 1 && Version != 2) || !ValidateSize(Heightfield.SizeX, Heightfield.SizeY, GridConfig) ||
		    Encoded.size() != size_t(Heightfield.SizeX) * Heightfield.SizeY * 4)
		{
			Ar.SetError();
			KRS_LOG(Error, "Landscape: invalid saved heightfield for {}", GetName());
			return;
		}
		Heightfield.Heights.SetNum(Heightfield.SizeX * Heightfield.SizeY);
		for (int32 I = 0; I < Heightfield.Heights.Num(); ++I)
		{
			uint16 H = 0;
			for (int32 N = 0; N < 4; ++N)
			{
				const char C = Encoded[size_t(I) * 4 + N];
				const int32 V = C >= '0' && C <= '9' ? C - '0' : C >= 'a' && C <= 'f' ? C - 'a' + 10 : -1;
				if (V < 0) { Ar.SetError(); return; }
				H = uint16((H << 4) | V);
			}
			Heightfield.Heights[I] = H;
		}
		bPendingResourceRestore = true;
		bLoadLegacyComponents = Version == 1;
		// Duplicate readers finish component deserialization later; World registers after the graph is read.
		if (!Ar.HasAnyPortFlags(EPropertyPortFlags::PPF_Duplicate))
		{
			bPendingResourceRestore = false;
			if (!RestoreComponents()) Ar.SetError();
			else Super::RegisterAllComponents();
		}
	}
}
