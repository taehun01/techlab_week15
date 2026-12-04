#include "EnginePCH.h"
#include "GameFramework/Actor/PortalActor.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraActor.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Render/SceneRenderData.h"
#include "Render/SceneViewTargets.h"

// 포탈 전면을 로컬 +X로 두고 기본 Torus를 세로로 세운다.
APortalActor::APortalActor()
{
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>("PortalRoot");
	SetRootComponent(Root);

	Frame = CreateDefaultSubobject<UStaticMeshComponent>("Frame");
	Frame->SetupAttachment(Root);
	Frame->SetRelativeRotation(FRotator(90.0f, 0.0f, 0.0f));
	Frame->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Torus"));
	Frame->SetCollisionProfileName(FName("NoCollision"));
	Frame->bGenerateOverlapEvents = false;
}

// 액터가 제거되면 보조 뷰의 GPU 자원도 해제한다.
APortalActor::~APortalActor() = default;

// 씬을 불러오거나 PIE로 복제한 뒤에도 현재 레벨에서 카메라를 찾는다.
const UCameraComponent* APortalActor::FindDestinationCamera() const
{
	if (DestinationCameraName.IsNone() || !GetLevel())
		return nullptr;

	for (AActor* Actor : GetLevel()->GetActors())
	{
		if (Actor && Actor->GetFName() == DestinationCameraName)
		{
			const ACameraActor* Camera = Cast<ACameraActor>(Actor);
			return Camera ? Camera->GetCameraComponent() : nullptr;
		}
	}
	return nullptr;
}
