#pragma once

#include "UObject/Class.h"

// T 또는 T의 자식 클래스만 가리킨다. 언리얼 TSubclassOf에서 필요한 부분만 쓴다.
// FClassProperty가 UClass*로 읽고 쓰므로 다른 멤버 변수나 가상 함수를 추가하지 않는다.
template <typename T>
class TSubclassOf
{
public:
	using ElementType = T;

	TSubclassOf() = default;
	TSubclassOf(UClass* InClass)
	    : Class(InClass)
	{
	}

	// T의 자식이 아닌 클래스가 들어 있으면 nullptr을 돌려준다.
	UClass* Get() const
	{
		// 실제로 Class가 T의 자식인지 체크가 이뤄지는 부분. 언리얼도 동일한 로직을 가짐
		return Class && Class->IsChildOf(T::StaticClass()) ? Class : nullptr;
	}

	operator UClass*() const { return Get(); }
	UClass* operator->() const { return Get(); }

private:
	UClass* Class = nullptr;
};