#include "EnginePCH.h"

#include "LuaActorRef.h"

#include <sol/sol.hpp>

#include "GameFrameWork/Actor.h"
#include "Components/ActorComponent.h"
#include "Engine/World.h"
#include "Engine/Level.h"

namespace
{
	// 레벨에서 빠진(파괴 예약된) 액터는 이미 없는 것으로 본다. 예전처럼 레벨 목록을 훑지 않고 약한 참조로 확인한다.
	AActor* ResolveActor(const TWeakObjectPtr<AActor>& Weak, const UWorld* World)
	{
		AActor* Actor = Weak.Get();
		if (!Actor || !World || Actor->GetWorld() != World || !Actor->GetLevel() || World->IsPendingDestroy(Actor))
			return nullptr;
		return Actor;
	}
}

FLuaActorRef FLuaActorRef::Make(AActor* InActor)
{
	FLuaActorRef Ref;
	if (InActor)
	{
		Ref.World = InActor->GetWorld();
		Ref.Actor = InActor;
		Ref.UUID = InActor->GetUUID();
	}
	return Ref;
}

AActor* FLuaActorRef::Get() const
{
	return ResolveActor(Actor, World);
}

AActor& Deref(const FLuaActorRef& Ref)
{
	AActor* Actor = Ref.Get();
	if (!Actor)
	{
		throw sol::error(std::format("Attempt to access a destroyed or invalid actor reference: {}", Ref.UUID));
	}
	return *Actor;
}

FLuaComponentRef FLuaComponentRef::Make(UActorComponent* InComponent)
{
	FLuaComponentRef Ref;
	if (InComponent)
	{
		AActor* InOwner = InComponent->GetOwner();
		Ref.Owner = InOwner;
		Ref.World = InOwner ? InOwner->GetWorld() : nullptr;
		Ref.Component = InComponent;
		Ref.UUID = InComponent->GetUUID();
	}
	return Ref;
}

UActorComponent* FLuaComponentRef::Get() const
{
	UActorComponent* Live = Component.Get();
	AActor* LiveOwner = ResolveActor(Owner, World);
	return Live && LiveOwner && Live->GetOwner() == LiveOwner ? Live : nullptr;
}

UActorComponent& Deref(const FLuaComponentRef& Ref)
{
	UActorComponent* Component = Ref.Get();
	if (!Component)
	{
		throw sol::error(std::format("Attempt to access a destroyed or invalid component reference: {}", Ref.UUID));
	}
	return *Component;
}