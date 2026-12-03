#include "EnginePCH.h"
#include "GameFramework/Actor/LevelTransitionTrigger.h"

#include "Asset/AssetManager.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameplayStatics.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"

ALevelTransitionTrigger::ALevelTransitionTrigger()
{
	PrimaryActorTick.bCanEverTick = true;

	BoxComponent = CreateDefaultSubobject<UBoxComponent>("BoxComponent");
	SetRootComponent(BoxComponent);
	BoxComponent->BoxExtent = FVector(100.0f, 100.0f, 100.0f);
	BoxComponent->ShapeColor = FColor(80, 160, 255, 255);
	BoxComponent->SetCollisionProfileName(FName("Trigger"));

	// 박스의 선은 클릭할 수 없으므로, 에디터에서 선택할 때 쓸 작은 큐브를 둔다.
	IconComponent = CreateDefaultSubobject<UStaticMeshComponent>("IconComponent");
	IconComponent->SetEditorIcon(true);
	IconComponent->SetHiddenInGame(true);
	IconComponent->SetHiddenInDetails(true);
	IconComponent->SetupAttachment(BoxComponent);
	IconComponent->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	IconComponent->SetMaterial(0, UAssetManager::GetAssetByPath<UMaterial>("EditorArrowMaterial"));
	IconComponent->SetRelativeScale3D(FVector(0.3f, 0.3f, 0.3f));
	IconComponent->SetCollisionProfileName(FName("NoCollision"));
	IconComponent->bGenerateOverlapEvents = false;
	IconComponent->SetCastShadow(false);
	IconComponent->SetReceiveShadow(false);
	IconComponent->bReceivesDecals = false;
}

void ALevelTransitionTrigger::BeginPlay()
{
	bHasTicked = false;
	bIsArmed = false;

	if (UPrimitiveComponent* TriggerComponent = Cast<UPrimitiveComponent>(GetRootComponent()))
	{
		// BeginPlay가 다시 호출되어도 한 번만 연결되게 한다.
		TriggerComponent->OnComponentBeginOverlap.RemoveAll(this);
		TriggerComponent->OnComponentBeginOverlap.AddDynamic(this, &ALevelTransitionTrigger::HandleBeginOverlap);
	}

	Super::BeginPlay();

	if (TargetLevel.empty())
		KRS_LOG(Warning, "{}: TargetLevel is empty", GetName());
}

void ALevelTransitionTrigger::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (!bHasTicked)
	{
		bHasTicked = true;
		return;
	}

	// 첫 Overlap 검사가 끝났다. 이제부터 들어오는 플레이어를 이동시킨다.
	bIsArmed = true;
	PrimaryActorTick.SetTickFunctionEnable(false);
}

void ALevelTransitionTrigger::HandleBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor,
                                                 UPrimitiveComponent* OtherComp)
{
	if (!bIsArmed || TargetLevel.empty() || !OtherComp)
		return;

	UWorld* World = GetWorld();
	APawn* PlayerPawn = World ? World->GetPlayerPawn() : nullptr;
	if (!PlayerPawn || OtherActor != PlayerPawn)
		return;

	// 메시 등 다른 컴포넌트의 이벤트는 무시하고, 캐릭터의 캡슐 같은 루트만 검사한다.
	if (OtherComp != PlayerPawn->GetRootComponent())
		return;

	KRS_LOG(Info, "{}: travel to {} (PlayerStart: {})", GetName(), TargetLevel, TargetPlayerStartTag.ToString());
	UGameplayStatics::OpenLevel(World, TargetLevel, TargetPlayerStartTag);
}