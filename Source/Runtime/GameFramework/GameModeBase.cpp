#include "EnginePCH.h"
#include "GameFramework/GameModeBase.h"

#include "Engine/World.h"
#include "Engine/Level.h"
#include "GameFramework/DefaultPawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"

AGameModeBase::AGameModeBase()
{
	SetActorEnableCollision(false);

	DefaultPawnClass = ADefaultPawn::StaticClass();
	// UE와 같이 엔진 기본값은 APlayerController. 게임 전용 컨트롤러는 게임의 GameMode가 정한다.
	PlayerControllerClass = APlayerController::StaticClass();
}

APlayerController* AGameModeBase::SpawnPlayerController()
{
	UWorld* World = GetWorld();
	if (!World)
		return nullptr;

	APlayerController* NewController = Cast<APlayerController>(World->SpawnActor(PlayerControllerClass));
	if (!NewController)
		KRS_LOG(Error, "{}: failed to spawn PlayerController", GetName());
	return NewController;
}

APlayerStart* AGameModeBase::FindPlayerStart(FName IncomingTag) const
{
	UWorld* World = GetWorld();
	ULevel* PersistentLevel = World ? World->GetPersistentLevel() : nullptr;
	if (!PersistentLevel)
		return nullptr;

	APlayerStart* FirstStart = nullptr;
	APlayerStart* UntaggedStart = nullptr;

	for (AActor* Actor : PersistentLevel->GetActors())
	{
		APlayerStart* Start = Cast<APlayerStart>(Actor);
		if (!Start)
			continue;

		if (!IncomingTag.IsNone() && Start->PlayerStartTag == IncomingTag)
			return Start;

		if (!FirstStart)
			FirstStart = Start;
		if (!UntaggedStart && Start->PlayerStartTag.IsNone())
			UntaggedStart = Start;
	}

	if (!IncomingTag.IsNone())
		KRS_LOG(Warning, "PlayerStart with tag '{}' was not found", IncomingTag.ToString());

	return UntaggedStart ? UntaggedStart : FirstStart;
}

APawn* AGameModeBase::SpawnDefaultPawnFor(const AActor* StartSpot)
{
	if (!StartSpot)
	{
		KRS_LOG(Warning, "No PlayerStart found. Spawning at the world origin");
		return SpawnDefaultPawnAtTransform(FTransform::Identity);
	}

	// 캐릭터가 기울지 않도록 Yaw만 쓰고, 크기는 적용하지 않는다.
	const FRotator StartRotation(0.0f, StartSpot->GetActorRotation().Yaw, 0.0f);
	const FTransform SpawnTransform(StartRotation, StartSpot->GetActorLocation());
	return SpawnDefaultPawnAtTransform(SpawnTransform);
}

APawn* AGameModeBase::SpawnDefaultPawnAtTransform(const FTransform& SpawnTransform)
{
	UWorld* World = GetWorld();
	if (!World || !DefaultPawnClass)
		return nullptr;

	APawn* NewPawn = Cast<APawn>(World->SpawnActor(DefaultPawnClass, NAME_None, &SpawnTransform));
	if (!NewPawn)
		KRS_LOG(Error, "{}: failed to spawn default Pawn", GetName());
	return NewPawn;
}