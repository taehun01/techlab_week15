#pragma once

#include "Core/Types.h"
#include "UObject/WeakObjectPtr.h"

class AActor;
class UWorld;
class UActorComponent;

// Lua가 들고 있는 액터 핸들. 액터가 파괴되면 Get()이 nullptr이 된다.
struct FLuaActorRef
{
	UWorld* World = nullptr;
	TWeakObjectPtr<AActor> Actor;
	uint32 UUID = 0; // Lua 쪽 비교·출력용 (Actor#UUID)

	static FLuaActorRef Make(AActor* Actor);

	// 살아 있고 같은 월드에 있으며 파괴 예약되지 않았으면 액터, 아니면 nullptr
	AActor* Get() const;
};

struct FLuaComponentRef
{
	UWorld* World = nullptr;
	TWeakObjectPtr<AActor> Owner;
	TWeakObjectPtr<UActorComponent> Component;
	uint32 UUID = 0;
	static FLuaComponentRef Make(UActorComponent* Component);
	// 살아 있으면 컴포넌트, 파괴됐으면 nullptr
	UActorComponent* Get() const;
};

AActor& Deref(const FLuaActorRef& Ref);
UActorComponent& Deref(const FLuaComponentRef& Ref);
