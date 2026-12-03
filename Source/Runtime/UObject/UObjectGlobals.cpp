#include "EnginePCH.h"
#include "UObjectGlobals.h"

#include "UObjectHash.h"

#include "Class.h"

#include "Core/HAL/UnrealMemory.h"

#include "Serialization/DuplicatedObject.h"
#include "Serialization/LargeMemoryData.h"
#include "Serialization/DuplicateDataWriter.h"
#include "Serialization/DuplicateDataReader.h"

namespace
{
	FObjectDuplicationParameters InitStaticDuplicateObjectParams(UObject const* SourceObject, UObject* DestOuter,
	                                                             const FName DestName, EObjectFlags FlagMask, UClass* DestClass)
	{
		FObjectDuplicationParameters Parameters(const_cast<UObject*>(SourceObject), DestOuter);
		if (!DestName.IsNone())
		{
			Parameters.DestName = DestName;
		}
		else if (SourceObject->GetOuter() != DestOuter)
		{
			// try to keep the object name consistent if possible
			if (FindObjectFast<UObject>(DestOuter, SourceObject->GetFName()) == nullptr)
			{
				Parameters.DestName = SourceObject->GetFName();
			}
		}

		Parameters.DestClass = DestClass ? DestClass : SourceObject->GetClass();
		Parameters.FlagMask = FlagMask;
		// do not allow duplication of the Mark flags nor the HasExternalPackage flag
		// Parameters.FlagMask = FlagMask & ~(RF_MarkAsRootSet | RF_MarkAsNative | RF_HasExternalPackage);
		// Parameters.InternalFlagMask = InternalFlagsMask;
		// Parameters.DuplicateMode = DuplicateMode;

		Parameters.PortFlags = EPropertyPortFlags::PPF_DuplicateForPIE;

		return Parameters;
	}
}

UObject* StaticConstructObject_Internal(const FStaticConstructObjectParameters& Params)
{
	bool bRecycled = false;
	const UClass* Class = Params.Class;
	if (!Class || !Class->Constructor)
		return nullptr;

	FName Name = Params.Name;
	if (Name == NAME_None)
	{
		Name = MakeUniqueObjectName(Params.Outer, Params.Class, Params.Name);
	}

	UObject* Object = StaticAllocateObject(Class, Params.Outer, Name, Params.SetFlags, true, &bRecycled);
	if (!Object)
		return nullptr;

	if (!bRecycled)
	{
		Class->Constructor(Object);
		HashObject(Object, Class);
		Object->PostConstruct();
	}

	return Object;
}

FName MakeUniqueObjectName(UObject* Outer, const UClass* Class, FName BaseName)
{
	if (!Class)
		return FName();

	// 이름을 따로 안 줬으면 Class 이름을 기본 이름으로 사용
	if (BaseName == NAME_None)
	{
		BaseName = FName(Class->Name);
	}

	// 로드된 객체는 저장된 이름(예: AActor_3)을 그대로 쓰지만 ClassUnique는 0부터 다시 시작하므로,
	// 같은 Outer 안에 이미 있는 이름이면 번호를 계속 올린다. (겹치면 StaticAllocateObject가 기존 객체를 덮어쓴다)
	// 끝 번호는 뗀 이름을 쓴다. ToString()을 쓰면 복사할 때마다 cube_0 → cube_0_1 → cube_0_1_2처럼 길어진다.
	const FString Base = BaseName.GetPlainNameString();
	FName Candidate;
	do
	{
		Candidate = FName(Base + "_" + std::to_string(Class->ClassUnique++));
	} while (StaticFindObjectFast(nullptr, Outer, Candidate) != nullptr);

	return Candidate;
}

UObject* StaticDuplicateObject(UObject const* SourceObject, UObject* DestOuter, const FName DestName, EObjectFlags FlagMask, UClass* DestClass)
{
	FObjectDuplicationParameters Parameters = InitStaticDuplicateObjectParams(SourceObject, DestOuter, DestName, FlagMask, DestClass);
	return StaticDuplicateObjectEx(Parameters);
}

UObject* StaticDuplicateObjectEx(FObjectDuplicationParameters& Parameters)
{
	UObject* Source = Parameters.SourceObject;
	if (!Source)
		return nullptr;

	UObject* DupRootObject = Parameters.DuplicationSeed.FindRef(Parameters.SourceObject);
	if (DupRootObject == nullptr)
	{
		UClass* DestClass = Parameters.DestClass ? Parameters.DestClass : Parameters.SourceObject->GetClass();
		FStaticConstructObjectParameters Params(DestClass);
		Params.Outer = Parameters.DestOuter;
		Params.Name = Parameters.DestName;
		Params.SetFlags = Parameters.ApplyFlags | Parameters.SourceObject->GetMaskedFlags(Parameters.FlagMask);
		DupRootObject = StaticConstructObject_Internal(Params);
		if (!DupRootObject)
		{
			KRS_LOG(Error, "StaticDuplicateObjectEx: failed to create duplicate of {}", Source->GetName());
			return nullptr;
		}
	}

	FDuplicatedObjectAnnotation DuplicatedObjectAnnotation;
	FLargeMemoryData ObjectData;
	TArray<UObject*> SerializedObjects; // Reader가 같은 순서로 읽도록 기록

	{
		FDuplicateDataWriter Writer(DuplicatedObjectAnnotation, ObjectData,
		                            Source, DupRootObject, Parameters.FlagMask, Parameters.ApplyFlags, Parameters.PortFlags);

		// Seed는 대응표에만 등록 (직렬화하지 않음). 루트는 Writer 생성자에서 이미 등록됨
		for (const auto& [SeedSource, SeedDup] : Parameters.DuplicationSeed)
			if (SeedSource != Source)
				DuplicatedObjectAnnotation.AddAnnotation(SeedSource, FDuplicatedObject(SeedDup));

		// 직렬화 중에 GetDuplicatedObject가 큐에 객체를 계속 추가하므로 Num()을 매번 확인
		for (int32 i = 0; i < Writer.UnserializedObjects.Num(); ++i)
		{
			UObject* Obj = Writer.UnserializedObjects[i];
			SerializedObjects.Add(Obj);
			Obj->Serialize(Writer);
		}
	}

	// 3. 읽기
	{
		FDuplicateDataReader Reader(DuplicatedObjectAnnotation, ObjectData, Parameters.PortFlags, Parameters.DestOuter);
		for (UObject* Src : SerializedObjects)
		{
			UObject* Dup = DuplicatedObjectAnnotation.GetAnnotation(Src).DuplicatedObject;
			Dup->Serialize(Reader);
		}
		if (Reader.IsError())
			KRS_LOG(Error, "StaticDuplicateObjectEx: read failed for {}", Source->GetName());
	}

	const bool bDuplicateForPIE = HasFlag(Parameters.PortFlags, EPropertyPortFlags::PPF_DuplicateForPIE);
	for (UObject* Src : SerializedObjects)
	{
		if (UObject* Dup = DuplicatedObjectAnnotation.GetAnnotation(Src).DuplicatedObject)
			Dup->PostDuplicate(bDuplicateForPIE);
	}

	// 4. 결과
	if (Parameters.CreatedObjects)
	{
		for (UObject* Src : SerializedObjects)
			Parameters.CreatedObjects->Add(Src, DuplicatedObjectAnnotation.GetAnnotation(Src).DuplicatedObject);
	}

	return DupRootObject;
}

UObject* StaticFindObjectFast(UClass* Class, UObject* InOuter, FName InName, EFindObjectFlags Flags, EObjectFlags ExclusiveFlags)
{
	const bool bExactClass = HasFlag(Flags, EFindObjectFlags::ExactClass);

	// Outer와 이름이 같은 객체만 검색표에서 바로 꺼낸다. (GUObjectArray 전체 순회 대신)
	const TArray<UObject*>* Bucket = FindObjectsWithOuterAndName(InOuter, InName);
	if (!Bucket)
		return nullptr;

	for (UObject* Obj : *Bucket)
	{
		if (!Obj)
			continue;

		// 제외 플래그: 이 플래그를 가진 객체는 못 찾은 것으로 친다
		if (Obj->HasAnyFlags(ExclusiveFlags))
			continue;

		// 클래스 검사: Class가 nullptr이면 클래스 무관
		if (Class && (bExactClass ? Obj->GetClass() != Class : !Obj->GetClass()->IsChildOf(Class)))
			continue;

		return Obj; // 처음 찾은 객체 반환
	}
	return nullptr;
}

UObject* StaticAllocateObject(const UClass* InClass, UObject* InOuter, FName InName, EObjectFlags InFlags, bool bCanRecycleSubobjects, bool* bOutRecycledSubobject)
{
	assert(InClass && InClass->Constructor);

	UObject* Obj = nullptr;
	if (InName == NAME_None)
	{
		InName = MakeUniqueObjectName(InOuter, InClass);
	}
	else
	{
		Obj = StaticFindObjectFast(nullptr, InOuter, InName);
		const bool bCanRecycle = Obj && bCanRecycleSubobjects &&
		                         Obj->HasAnyFlags(EObjectFlags::RF_DefaultSubObject) && Obj->GetClass()->IsChildOf(InClass);
		if (Obj && !bCanRecycle)
		{
			// 기존 객체를 같은 메모리에 다시 생성하면 그 객체를 가리키던 포인터가 모르는 사이에
			// 다른 객체(혹은 다른 크기의 객체)를 가리키게 된다. 파괴하지 않고 새 이름을 준다.
			KRS_LOG(Warning, "Object name '{}' already exists in this outer, renamed", InName.ToString());
			InName = MakeUniqueObjectName(InOuter, InClass, InName);
			Obj = nullptr;
		}
	}
	bool bSubObject = false;
	if (!Obj)
	{
		// GUObjectAllocator.AllocateUObject
		Obj = static_cast<UObject*>(UObject::operator new(InClass->Size));
	}
	else
	{
		bSubObject = true; // 재활용: 파괴하지 않음
		Obj->SetFlags(InFlags);
	}

	if (!bSubObject)
	{
		FMemory::Memzero(Obj, InClass->Size);
		// UE: new (Obj) UObjectBase(...). 생성자보다 먼저 Class/Outer/Name/Flags를 채운다.
		::new (static_cast<void*>(Obj)) UObjectBase(const_cast<UClass*>(InClass), InFlags, InOuter, InName);
	}
	if (bOutRecycledSubobject)
		*bOutRecycledSubobject = bSubObject;

	return Obj;
}

FStaticConstructObjectParameters::FStaticConstructObjectParameters(const UClass* InClass)
    : Class(InClass)
{
}

FObjectDuplicationParameters::FObjectDuplicationParameters(UObject* InSourceObject, UObject* InDestOuter)
    : SourceObject(InSourceObject), DestOuter(InDestOuter), DestName(NAME_None), FlagMask(EObjectFlags::RF_AllFlags), ApplyFlags(EObjectFlags::RF_NoFlags), PortFlags(EPropertyPortFlags::PPF_None)
{
}
