#pragma once

#include "UObject/Object.h"
#include "UObject/UObjectHash.h"


// 객체를 소유하지 않고 가리키며, 객체가 지워졌으면 Get()이 nullptr을 돌려준다 (UE의 FWeakObjectPtr).
// UE는 GUObjectArray 인덱스 + 일련번호로 확인하지만, 이 엔진은 지울 때 배열 자리를 옮기므로(swap-remove)
// 인덱스가 고정되지 않는다. 대신 주소 + 클래스 + UUID를 저장하고, 클래스별 검색표에 그 주소가 있고
// UUID까지 같을 때만 살아 있다고 본다. 같은 주소에 새 객체가 생겨도 UUID가 달라 구분된다.
struct FWeakObjectPtr
{
	FWeakObjectPtr() = default;
	FWeakObjectPtr(const UObject* Object) { Set(Object); }

	FWeakObjectPtr& operator=(const UObject* Object)
	{
		Set(Object);
		return *this;
	}

	void Set(const UObject* Object)
	{
		ObjectPtr = const_cast<UObject*>(Object);
		ObjectClass = Object ? Object->GetClass() : nullptr;
		ObjectUUID = Object ? Object->GetUUID() : 0;
	}

	void Reset() { Set(nullptr); }

	// 살아 있으면 객체, 지워졌거나 비어 있으면 nullptr.
	UObject* Get() const
	{
		if (!ObjectPtr)
			return nullptr;
		uint32 LiveUUID = 0;
		return TryGetLiveObjectUUID(ObjectPtr, ObjectClass, LiveUUID) && LiveUUID == ObjectUUID ? ObjectPtr : nullptr;
	}

	bool IsValid() const { return Get() != nullptr; }

	// 한 번 무언가를 가리켰지만 그 객체가 지금은 없다.
	bool IsStale() const { return ObjectPtr && !IsValid(); }

	// 아무것도 가리킨 적이 없거나 Reset됐다.
	bool IsExplicitlyNull() const { return ObjectPtr == nullptr; }

	// 같은 객체를 가리키는지 비교한다. 살아 있는지와는 무관하다 (UE와 같다).
	// (!=는 C++20이 ==로부터 만들어 준다)
	bool operator==(const FWeakObjectPtr& Other) const { return ObjectPtr == Other.ObjectPtr && ObjectUUID == Other.ObjectUUID; }

	uint32 GetObjectUUID() const { return ObjectUUID; }

private:
	UObject* ObjectPtr = nullptr;
	const UClass* ObjectClass = nullptr; // 클래스별 검색표로 빠르게 찾기 위해 (없으면 전체 배열을 훑는다)
	uint32 ObjectUUID = 0;
};

// 타입이 있는 약한 참조 (UE의 TWeakObjectPtr).
template <typename T>
class TWeakObjectPtr
{
	// T는 전방 선언만 된 상태로 멤버 선언에 쓸 수 있어야 하므로(UE와 같다) 클래스 단위 static_assert는 두지 않는다.
	// T가 UObject 파생이 아니면 Get()의 static_cast에서 컴파일 오류가 난다.
public:
	TWeakObjectPtr() = default;
	TWeakObjectPtr(std::nullptr_t) {}
	TWeakObjectPtr(const T* Object) : Weak(Object) {}

	TWeakObjectPtr& operator=(const T* Object)
	{
		Weak = Object;
		return *this;
	}
	TWeakObjectPtr& operator=(std::nullptr_t)
	{
		Weak.Reset();
		return *this;
	}

	T* Get() const { return static_cast<T*>(Weak.Get()); }
	bool IsValid() const { return Weak.IsValid(); }
	bool IsStale() const { return Weak.IsStale(); }
	bool IsExplicitlyNull() const { return Weak.IsExplicitlyNull(); }
	void Reset() { Weak.Reset(); }

	explicit operator bool() const { return IsValid(); }
	T* operator->() const { return Get(); }
	T& operator*() const { return *Get(); }

	// (!=와 좌우를 바꾼 비교는 C++20이 ==로부터 만들어 준다)
	bool operator==(const TWeakObjectPtr& Other) const { return Weak == Other.Weak; }
	// 원시 포인터와의 비교는 살아 있는 객체 기준이다. 지워진 대상은 nullptr과 같다.
	bool operator==(const T* Object) const { return Get() == Object; }

	uint32 GetObjectUUID() const { return Weak.GetObjectUUID(); }

private:
	FWeakObjectPtr Weak;
};
