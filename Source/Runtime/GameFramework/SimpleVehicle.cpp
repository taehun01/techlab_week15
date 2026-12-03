#include "EnginePCH.h"
#include "GameFramework/SimpleVehicle.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Asset/AssetManager.h"
#include "Render/Material.h"

namespace
{
	const char* const WheelHubNames[] = {"WheelHub_FL", "WheelHub_FR", "WheelHub_RL", "WheelHub_RR"};
	const char* const WheelSpokeNames[] = {"WheelSpoke_FL", "WheelSpoke_FR", "WheelSpoke_RL", "WheelSpoke_RR"};

	// 기본 재질의 인스턴스를 만들어 색만 바꾼다 (Lua SetColor와 같은 방식). 기본 재질이 아직 없으면 nullptr = 메시 기본값.
	UMaterial* MakeColorMaterial(float R, float G, float B, float Shininess = 32.0f)
	{
		UMaterial* Material = UMaterial::CreateInstance(UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"));
		if (Material)
		{
			Material->BaseColor = FVector4(R, G, B, 1.0f);
			Material->Shininess = Shininess;
		}
		return Material;
	}

	// 시각용 부품 하나: Cube(100cm)를 Size(cm) 크기로 늘려 Center(부모 로컬, cm)에 둔다. 충돌은 없다.
	UStaticMeshComponent* SetupBodyPart(UStaticMeshComponent* Part, USceneComponent* Parent, const FVector& Center, const FVector& Size, UMaterial* Material)
	{
		Part->SetupAttachment(Parent);
		Part->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
		Part->SetRelativeLocation(Center);
		Part->SetRelativeScale3D(Size / 100.0f);
		Part->SetCollisionProfileName(FName("NoCollision"));
		Part->SetMaterial(0, Material);
		return Part;
	}
}

void ASimpleVehicle::SetBodyColor(const FLinearColor& Color)
{
	UMaterial* PaintMaterial = MakeColorMaterial(Color.R, Color.G, Color.B, 64.0f);
	for (UStaticMeshComponent* Part : {Mesh, Roof})
		if (Part)
			Part->SetMaterial(0, PaintMaterial);
}

ASimpleVehicle::ASimpleVehicle()
{
	// 시각용 차체 (충돌 없음). 상자 여러 개로 빨간 승용차 모양을 만든다. 좌표는 섀시 로컬 cm, +X가 앞이다.
	// 섀시 충돌 상자(450 x 180 x 80, 중심 0)와 같은 길이를 쓰고, 폭은 조금 좁혀 바퀴가 옆으로 드러나게 한다.
	UMaterial* PaintMaterial = MakeColorMaterial(0.78f, 0.05f, 0.04f, 64.0f);
	UMaterial* GlassMaterial = MakeColorMaterial(0.07f, 0.09f, 0.13f, 128.0f);
	UMaterial* TrimMaterial = MakeColorMaterial(0.08f, 0.08f, 0.09f, 8.0f);
	UMaterial* HeadlightMaterial = MakeColorMaterial(1.0f, 0.95f, 0.75f, 128.0f);
	UMaterial* TaillightMaterial = MakeColorMaterial(1.0f, 0.12f, 0.08f, 64.0f);
	UMaterial* TireMaterial = MakeColorMaterial(0.04f, 0.04f, 0.04f, 4.0f);
	UMaterial* HubMaterial = MakeColorMaterial(0.72f, 0.73f, 0.76f, 96.0f);
	UMaterial* SpokeMaterial = MakeColorMaterial(0.25f, 0.26f, 0.28f, 32.0f);

	// 아래 차체 (부모가 만든 Mesh = GetMesh)
	SetupBodyPart(Mesh, Chassis, FVector(0.0f, 0.0f, -20.0f), FVector(450.0f, 170.0f, 45.0f), PaintMaterial);
	// 유리 캐빈과 지붕. 캐빈은 가운데보다 조금 뒤에 둔다.
	SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Cabin"), Chassis,
	              FVector(-20.0f, 0.0f, 22.5f), FVector(220.0f, 150.0f, 40.0f), GlassMaterial);
	Roof = SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Roof"), Chassis,
	                     FVector(-25.0f, 0.0f, 46.5f), FVector(200.0f, 156.0f, 8.0f), PaintMaterial);
	// 앞: 그릴, 헤드라이트 / 뒤: 테일라이트 / 앞뒤 범퍼
	SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Grille"), Chassis,
	              FVector(226.0f, 0.0f, -22.0f), FVector(4.0f, 70.0f, 12.0f), TrimMaterial);
	SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Headlight_L"), Chassis,
	              FVector(226.0f, -55.0f, -6.0f), FVector(4.0f, 30.0f, 12.0f), HeadlightMaterial);
	SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Headlight_R"), Chassis,
	              FVector(226.0f, 55.0f, -6.0f), FVector(4.0f, 30.0f, 12.0f), HeadlightMaterial);
	SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Taillight_L"), Chassis,
	              FVector(-226.0f, -55.0f, -6.0f), FVector(4.0f, 30.0f, 10.0f), TaillightMaterial);
	SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Taillight_R"), Chassis,
	              FVector(-226.0f, 55.0f, -6.0f), FVector(4.0f, 30.0f, 10.0f), TaillightMaterial);
	SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Bumper_F"), Chassis,
	              FVector(228.0f, 0.0f, -38.0f), FVector(12.0f, 172.0f, 10.0f), TrimMaterial);
	SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>("Bumper_R"), Chassis,
	              FVector(-228.0f, 0.0f, -38.0f), FVector(12.0f, 172.0f, 10.0f), TrimMaterial);

	// 바퀴: 엔진 Cylinder(반지름 100, 높이 100, 축 Z)가 바퀴 메시 규격과 같아서 그대로 쓴다.
	for (int32 Index = 0; Index < NumWheels; ++Index)
	{
		WheelMeshes[Index]->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cylinder"));
		WheelMeshes[Index]->SetMaterial(0, TireMaterial);

		// 휠 허브와 스포크는 타이어 메시의 자식이라 크기(반지름, 폭)와 구르는 회전을 그대로 따라간다.
		// 타이어 로컬 단위(반지름 100, 폭 100, 축 Z)로 둔다. 양옆으로 살짝 튀어나오게 해서 바깥에서 보이게 한다.
		UStaticMeshComponent* Hub = CreateDefaultSubobject<UStaticMeshComponent>(WheelHubNames[Index]);
		Hub->SetupAttachment(WheelMeshes[Index]);
		Hub->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cylinder"));
		Hub->SetRelativeScale3D(FVector(0.6f, 0.6f, 1.08f));
		Hub->SetCollisionProfileName(FName("NoCollision"));
		Hub->SetMaterial(0, HubMaterial);
		// 바퀴가 도는 게 보이도록 허브를 가로지르는 막대
		SetupBodyPart(CreateDefaultSubobject<UStaticMeshComponent>(WheelSpokeNames[Index]), WheelMeshes[Index],
		              FVector::ZeroVector, FVector(160.0f, 22.0f, 112.0f), SpokeMaterial);
	}
}
