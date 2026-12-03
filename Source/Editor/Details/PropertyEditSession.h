#pragma once
#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "UObject/WeakObjectPtr.h"
class AActor;
class UWorld;
class FProperty;
class FEditorUndoHistory;

// 한 번의 사용자 편집을 선택 수와 무관하게 하나의 Undo로 기록한다.
class FPropertyEditSession
{
public:
	void Configure(UWorld* InWorld, FEditorUndoHistory* InHistory);
	void BeginChange(const TArray<UObject*>& Objects);
	void EndFrame();
	void Commit();
	void Reset();
	void DiscardActor(AActor* Actor);
	bool HasPendingChanges() const { return !Snapshots.IsEmpty(); }

private:
	struct FSnapshot
	{
		TWeakObjectPtr<UObject> Object;
		TArray<uint8> Before;
	};
	UWorld* World = nullptr;
	FEditorUndoHistory* History = nullptr;
	TArray<FSnapshot> Snapshots;
	uint32 InteractionId = 0;
};

class FScopedPropertyEditSession
{
public:
	explicit FScopedPropertyEditSession(FPropertyEditSession& Session);
	~FScopedPropertyEditSession();
	FScopedPropertyEditSession(const FScopedPropertyEditSession&) = delete;
	FScopedPropertyEditSession& operator=(const FScopedPropertyEditSession&) = delete;

private:
	FPropertyEditSession* Previous;
};

// 자식 멤버의 변경도 최상위 프로퍼티 이름으로 소유 객체에 알린다.
class FScopedPropertyTargets
{
public:
	FScopedPropertyTargets(const TArray<UObject*>& Objects, const FProperty* Property = nullptr);
	~FScopedPropertyTargets();
	FScopedPropertyTargets(const FScopedPropertyTargets&) = delete;
	FScopedPropertyTargets& operator=(const FScopedPropertyTargets&) = delete;

private:
	friend class FScopedPropertyEdit;
	const FScopedPropertyTargets* Previous;
	const TArray<UObject*>& Objects;
	const FProperty* Property;
};

// UI를 그릴 때가 아니라 값을 바꾸기 직전에 생성한다.
class FScopedPropertyEdit
{
public:
	FScopedPropertyEdit();
	FScopedPropertyEdit(const TArray<UObject*>& Objects, const FProperty* Property);
	~FScopedPropertyEdit();
	FScopedPropertyEdit(const FScopedPropertyEdit&) = delete;
	FScopedPropertyEdit& operator=(const FScopedPropertyEdit&) = delete;

private:
	void Begin(const TArray<UObject*>& Objects, const FProperty* Property);
	TArray<TWeakObjectPtr<UObject>> NotifyObjects;
	const FProperty* NotifyProperty = nullptr;
};
