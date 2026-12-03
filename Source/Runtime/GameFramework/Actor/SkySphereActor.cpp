#include "EnginePCH.h"
#include "SkySphereActor.h"
#include "Asset/AssetManager.h"

ASkySphereActor::ASkySphereActor()
{
	SkySphereComponent = CreateDefaultSubobject<USkySphereComponent>("USkySphereComponent");
	SetRootComponent(SkySphereComponent);

	BillboardComponent = CreateDefaultSubobject<UBillboardComponent>("UBillboardComponent");
	BillboardComponent->SetEditorIcon(true);
	BillboardComponent->SetHiddenInGame(true);
	BillboardComponent->SetupAttachment(SkySphereComponent);
	BillboardComponent->SetHiddenInDetails(true);

	UMaterial* Base = UAssetManager::GetAssetByPath<UMaterial>("BillboardMaterial");
	UTexture2D* Icon = UAssetManager::Get().LoadTexture("Engine/Icons/Sky.png");
	if (Base && Icon)
	{
		UMaterial* IconMat = UMaterial::CreateInstance(Base);
		IconMat->Textures[0] = Icon;
		BillboardComponent->SetMaterial(0, IconMat);
	}
}
