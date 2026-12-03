#include "EnginePCH.h"
#include "Editor/Details/DetailsPrivate.h"
#include "Editor/Details/PropertyHandle.h"

namespace
{
	thread_local FPropertyEditSession* GPropertyEditSession = nullptr;
	thread_local const FScopedPropertyTargets* GPropertyTargets = nullptr;
	AActor* PropertyOwner(UObject* Object)
	{
		if (auto* Actor = Cast<AActor>(Object))
			return Actor;
		auto* Component = Cast<UActorComponent>(Object);
		return Component ? Component->GetOwner() : nullptr;
	}
}
void FPropertyEditSession::Configure(UWorld* InWorld, FEditorUndoHistory* InHistory)
{
	if (World != InWorld || History != InHistory)
		Reset();
	World = InWorld;
	History = InHistory;
}
void FPropertyEditSession::BeginChange(const TArray<UObject*>& Objects)
{
	if (!History || !History->CanRecord() || !World)
		return;
	const uint32 CurrentId = ImGui::GetCurrentContext()
	                             ? (ImGui::GetActiveID() ? ImGui::GetActiveID() : GImGui->LastItemData.ID)
	                             : 0;
	if (HasPendingChanges() && CurrentId != InteractionId)
		Commit();
	if (!HasPendingChanges())
		InteractionId = CurrentId;
	for (UObject* Object : Objects)
	{
		AActor* Actor = PropertyOwner(Object);
		if (!Actor || Actor->GetWorld() != World)
			continue;
		bool bTracked = false;
		for (const FSnapshot& Snapshot : Snapshots)
			bTracked |= Snapshot.Object.Get() == Object;
		if (bTracked)
			continue;
		FSnapshot Snapshot;
		Snapshot.Object = Object;
		if (EditorUndoUtils::CaptureObjectBytes(Object, Snapshot.Before))
			Snapshots.Add(std::move(Snapshot));
	}
}
void FPropertyEditSession::Commit()
{
	auto Pending = std::move(Snapshots);
	Snapshots.Empty();
	InteractionId = 0;
	if (!World || !History || !History->CanRecord())
		return;
	TArray<TUniquePtr<IEditorUndoCommand>> Commands;
	TArray<FName> ActorNames;
	for (FSnapshot& Snapshot : Pending)
	{
		UObject* Object = Snapshot.Object.Get();
		AActor* Actor = PropertyOwner(Object);
		if (!Actor || Actor->GetWorld() != World)
			continue;
		TArray<uint8> After;
		if (!EditorUndoUtils::CaptureObjectBytes(Object, After) || After == Snapshot.Before)
			continue;
		const FName ActorName = Actor->GetFName();
		const FName ComponentName = Object == Actor ? FName() : Object->GetFName();
		if (ActorNames.Find(ActorName) == INDEX_NONE)
			ActorNames.Add(ActorName);
		Commands.Add(EditorUndoUtils::MakeObjectBytesCommand("Edit Properties", ActorName, ComponentName,
		                                                     std::move(Snapshot.Before), std::move(After)));
	}
	if (Commands.Num() == 1)
		History->Push(std::move(Commands[0]));
	else if (!Commands.IsEmpty())
		History->Push(EditorUndoUtils::MakeCompositeCommand("Edit Properties", std::move(Commands), ActorNames, ActorNames));
}
void FPropertyEditSession::EndFrame()
{
	if (HasPendingChanges() && (!ImGui::GetCurrentContext() || !ImGui::GetActiveID() || ImGui::GetActiveID() != InteractionId))
		Commit();
}
void FPropertyEditSession::Reset()
{
	Snapshots.Empty();
	InteractionId = 0;
}
void FPropertyEditSession::DiscardActor(AActor* Actor)
{
	for (int32 Index = Snapshots.Num() - 1; Index >= 0; --Index)
		if (!Snapshots[Index].Object.IsValid() || PropertyOwner(Snapshots[Index].Object.Get()) == Actor)
			Snapshots.RemoveAt(Index);
}
FScopedPropertyEditSession::FScopedPropertyEditSession(FPropertyEditSession& Session) : Previous(GPropertyEditSession)
{
	GPropertyEditSession = &Session;
}
FScopedPropertyEditSession::~FScopedPropertyEditSession()
{
	GPropertyEditSession = Previous;
}
FScopedPropertyTargets::FScopedPropertyTargets(const TArray<UObject*>& InObjects, const FProperty* InProperty)
    : Previous(GPropertyTargets), Objects(InObjects), Property(InProperty)
{
	if (Previous && Previous->Property && Previous->Objects == Objects)
		Property = Previous->Property;
	GPropertyTargets = this;
}
FScopedPropertyTargets::~FScopedPropertyTargets()
{
	GPropertyTargets = Previous;
}
FScopedPropertyEdit::FScopedPropertyEdit()
{
	if (GPropertyTargets)
		Begin(GPropertyTargets->Objects, GPropertyTargets->Property);
}
FScopedPropertyEdit::FScopedPropertyEdit(const TArray<UObject*>& Objects, const FProperty* Property)
{
	if (GPropertyTargets && GPropertyTargets->Property && GPropertyTargets->Objects == Objects)
		Property = GPropertyTargets->Property;
	Begin(Objects, Property);
}
void FScopedPropertyEdit::Begin(const TArray<UObject*>& Objects, const FProperty* Property)
{
	NotifyProperty = Property;
	if (GPropertyEditSession)
		GPropertyEditSession->BeginChange(Objects);
	if (Property)
		for (UObject* Object : Objects)
			if (Object)
				NotifyObjects.Add(Object);
}
FScopedPropertyEdit::~FScopedPropertyEdit()
{
	if (NotifyProperty)
		for (const auto& Weak : NotifyObjects)
			if (UObject* Object = Weak.Get())
				Object->PostEditChangeProperty(*NotifyProperty);
}
bool FPropertyHandle::CanEdit() const
{
	return IsValid() && !Property.HasAnyFlags(CPF_EditConst);
}

// 프로퍼티 타입별 값 위젯과 다중 선택 편집 (UE PropertyEditor 모듈의 값 위젯 부분).
namespace DetailsPrivate
{
	TMap<const UScriptStruct*, FPropertyEditor::FStructDrawer>& GetStructDrawers()
	{
		static TMap<const UScriptStruct*, FPropertyEditor::FStructDrawer> Drawers;
		return Drawers;
	}

	// TSubclassOf 콤보박스. 여러 객체를 선택했으면 모두 같은 값으로 바꾼다.
	bool DrawClassPicker(const char* Label, const FClassProperty& Property, const TArray<void*>& ValuePtrs)
	{
		if (!Property.MetaClass || ValuePtrs.IsEmpty())
		{
			ImGui::TextDisabled("(No class info)");
			return false;
		}

		UClass* Current = FClassProperty::GetPropertyValue(ValuePtrs[0]);
		bool bMixed = false;
		for (void* Ptr : ValuePtrs)
		{
			if (FClassProperty::GetPropertyValue(Ptr) != Current)
			{
				bMixed = true;
				break;
			}
		}

		bool bChanged = false;
		auto SetAll = [&](UClass* NewClass)
		{
			FScopedPropertyEdit Change;
			for (void* Ptr : ValuePtrs)
				FClassProperty::GetPropertyValue(Ptr) = NewClass;
			bChanged = true;
		};

		const FString Preview = bMixed ? "Multiple Values" : (Current ? Current->Name : "None");
		if (ImGui::BeginCombo(Label, Preview.c_str()))
		{
			const bool bNoneSelected = !bMixed && !Current;
			if (ImGui::Selectable("None", bNoneSelected) && !bNoneSelected)
				SetAll(nullptr);

			// GetDerivedClasses는 부모 클래스를 포함하지 않으므로 직접 넣는다.
			TArray<UClass*> Classes;
			Classes.Add(Property.MetaClass);
			GetDerivedClasses(Property.MetaClass, Classes);
			std::sort(Classes.begin(), Classes.end(),
			          [](const UClass* A, const UClass* B)
			          { return A->Name < B->Name; });

			for (UClass* Class : Classes)
			{
				// 추상 클래스는 생성자가 없으므로 고를 수 없게 한다.
				if (!Class->Constructor)
					continue;

				const bool bSelected = !bMixed && Class == Current;
				if (ImGui::Selectable(Class->Name.c_str(), bSelected) && !bSelected)
					SetAll(Class);
				if (bSelected)
					ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		return bChanged;
	}

	// 프로퍼티 타입에 맞는 위젯 하나를 그린다. 값이 바뀌면 true
	// UE도 FProperty는 위젯을 모르고, 에디터(PropertyEditor 모듈)가 CastField로 타입을 보고 위젯을 고른다.
	// float/int/uint32/bool/enum 값 위젯. 단일·다중 선택이 같은 코드를 쓴다 (객체 1개면 단일 선택).
	// 처리한 타입이면 bHandled를 true로 하고, 값이 바뀌었으면 true를 돌려준다.
	static bool DrawSimplePropertyWidget(const FPropertyHandle& Handle, const char* Label, const FPropertyMeta* MetaOverride, bool& bHandled)
	{
		const FProperty& Property = Handle.GetProperty();
		auto MetaOf = [MetaOverride](const FNumericProperty& Numeric) -> const FPropertyMeta&
		{
			return MetaOverride ? *MetaOverride : Numeric.Meta;
		};
		constexpr float FloatEps = 1e-4f;
		bHandled = true;

		if (const FFloatProperty* FloatProperty = CastField<FFloatProperty>(&Property))
		{
			float Value = 0.0f;
			const bool bMixed = Handle.GetValue(Value, [FloatProperty](void* Ptr)
			                                    { return FloatProperty->GetPropertyValue(Ptr); }, [](float A, float B)
			                                    { return std::abs(A - B) <= FloatEps; }) == FPropertyAccess::MultipleValues;
			const FPropertyMeta& Meta = MetaOf(*FloatProperty);
			const FDragSettings Drag = GetDragSettings(Meta, 0.1f);
			if (!ImGui::DragFloat(Label, &Value, Drag.Speed, Drag.Min, Drag.Max, bMixed ? "Multiple Values" : "%.3f"))
				return false;
			ClampToMeta(&Value, 1, Meta);
			Handle.SetValue([FloatProperty, Value](void* Ptr)
			                { FloatProperty->GetPropertyValue(Ptr) = Value; });
			return true;
		}
		if (const FIntProperty* IntProperty = CastField<FIntProperty>(&Property))
		{
			int32 Value = 0;
			const bool bMixed = Handle.GetValue(Value, [IntProperty](void* Ptr)
			                                    { return IntProperty->GetPropertyValue(Ptr); }, [](int32 A, int32 B)
			                                    { return A == B; }) == FPropertyAccess::MultipleValues;
			const FPropertyMeta& Meta = MetaOf(*IntProperty);
			const FDragSettings Drag = GetDragSettings(Meta, 1.0f);
			if (!ImGui::DragInt(Label, &Value, Drag.Speed, ToIntBound(Drag.Min), ToIntBound(Drag.Max), bMixed ? "Multiple Values" : "%d"))
				return false;
			if (Meta.HasClamp())
				Value = ToIntBound(std::clamp(static_cast<float>(Value), Meta.ClampMin, Meta.ClampMax));
			Handle.SetValue([IntProperty, Value](void* Ptr)
			                { IntProperty->GetPropertyValue(Ptr) = Value; });
			return true;
		}
		if (const FUInt32Property* UIntProperty = CastField<FUInt32Property>(&Property))
		{
			uint32 Value = 0;
			const bool bMixed = Handle.GetValue(Value, [UIntProperty](void* Ptr)
			                                    { return UIntProperty->GetPropertyValue(Ptr); }, [](uint32 A, uint32 B)
			                                    { return A == B; }) == FPropertyAccess::MultipleValues;
			const FPropertyMeta& Meta = MetaOf(*UIntProperty);
			const FDragSettings Drag = GetDragSettings(Meta, 1.0f);
			const uint32 Min = ToUIntBound(Drag.Min);
			const uint32 Max = Drag.Min < Drag.Max ? ToUIntBound(Drag.Max) : UINT_MAX;
			if (!ImGui::DragScalar(Label, ImGuiDataType_U32, &Value, Drag.Speed, &Min, &Max, bMixed ? "Multiple Values" : "%u"))
				return false;
			if (Meta.HasClamp())
				Value = ToUIntBound(std::clamp(static_cast<float>(Value), Meta.ClampMin, Meta.ClampMax));
			Handle.SetValue([UIntProperty, Value](void* Ptr)
			                { UIntProperty->GetPropertyValue(Ptr) = Value; });
			return true;
		}
		if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(&Property))
		{
			bool Value = false;
			const bool bMixed = Handle.GetValue(Value, [BoolProperty](void* Ptr)
			                                    { return BoolProperty->GetPropertyValue(Ptr); }, [](bool A, bool B)
			                                    { return A == B; }) == FPropertyAccess::MultipleValues;
			// 값이 섞여 있으면 체크 상자를 "-"로 보이고, 누르면 모두 켠다 (UE와 같다).
			bool Display = bMixed ? false : Value;
			ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, bMixed);
			const bool bClicked = ImGui::Checkbox(Label, &Display);
			ImGui::PopItemFlag();
			if (!bClicked)
				return false;
			const bool NewValue = bMixed ? true : Display;
			Handle.SetValue([BoolProperty, NewValue](void* Ptr)
			                { BoolProperty->GetPropertyValue(Ptr) = NewValue; });
			return true;
		}
		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(&Property))
		{
			// UENUM: 이름 목록으로 콤보박스를 그린다. UMETA(Hidden) 항목은 목록에서 뺀다.
			const FEnumInfo* EnumInfo = EnumProperty->Enum;
			if (!EnumInfo)
			{
				ImGui::TextDisabled("(No enum info)");
				return false;
			}
			int64 Current = 0;
			const bool bMixed = Handle.GetValue(Current, [EnumProperty](void* Ptr)
			                                    { return EnumProperty->GetValue(Ptr); }, [](int64 A, int64 B)
			                                    { return A == B; }) == FPropertyAccess::MultipleValues;
			bool bChanged = false;
			const FString Preview = bMixed ? FString("Multiple Values") : EnumInfo->ToName(Current);
			if (ImGui::BeginCombo(Label, Preview.c_str()))
			{
				for (const FEnumEntry& Entry : EnumInfo->Entries)
				{
					if (Entry.bHidden)
						continue;
					const bool bSelected = !bMixed && Entry.Value == Current;
					if (ImGui::Selectable(Entry.Name.c_str(), bSelected) && !bSelected)
					{
						const int64 NewValue = Entry.Value;
						Handle.SetValue([EnumProperty, NewValue](void* Ptr)
						                { EnumProperty->SetValue(Ptr, NewValue); });
						bChanged = true;
					}
					if (bSelected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
			return bChanged;
		}

		bHandled = false;
		return false;
	}

	static bool DrawPropertyHandleValue(const FPropertyHandle& Handle, const char* Label, ImFont* CustomFont,
	                                    const FPropertyMeta* MetaOverride = nullptr, const char* DisplayLabel = nullptr);

	bool DrawPropertyValue(UObject* Object, const FProperty& Property, void* ValuePtr, const char* Label, ImFont* CustomFont, const FPropertyMeta* MetaOverride)
	{
		TArray<UObject*> Objects;
		TArray<void*> Values;
		Objects.Add(Object);
		Values.Add(ValuePtr);
		return DrawPropertyHandleValue(FPropertyHandle(Property, Objects, Values), Label, CustomFont, MetaOverride);
	}

	bool ShouldShowEditorProperty(UObject* Object, const FProperty& Property)
	{
		if (!Property.HasAnyFlags(CPF_Edit))
			return false;
		if (auto* Component = Cast<USceneComponent>(Object); Component && !Component->CanEditTransform())
			return Property.Name != "Mobility";
		return true;
	}

	bool IsEditorPropertyReadOnly(UObject* Object, const FProperty& Property)
	{
		if (Property.HasAnyFlags(CPF_EditConst))
			return true;
		const auto* Component = Cast<USceneComponent>(Object);
		return Property.Name == "Transform" && Component && !Component->CanEditTransform();
	}

	bool ShouldShowEditorProperty(const TArray<UObject*>& Objects, const FProperty& Property)
	{
		for (auto* Object : Objects)
			if (!ShouldShowEditorProperty(Object, Property))
				return false;
		return !Objects.IsEmpty();
	}

	// 프로퍼티 한 줄: 라벨과 값 위젯. 값이 바뀌면 true
	// Container는 프로퍼티를 가진 메모리 (UObject 멤버면 객체, USTRUCT 멤버면 그 구조체 값)
	static bool DrawPropertyHandleRow(const TArray<UObject*>& Objects, const TArray<void*>& Containers,
	                                  const FProperty& Property, ImFont* CustomFont,
	                                  const FPropertyMeta* MetaOverride = nullptr, const char* DisplayLabel = nullptr);

	bool DrawPropertyRow(UObject* Object, void* Container, const FProperty& Property, ImFont* CustomFont,
	                     const FPropertyMeta* MetaOverride, const char* DisplayLabel)
	{
		TArray<UObject*> Objects;
		TArray<void*> Containers;
		Objects.Add(Object);
		Containers.Add(Container);
		return DrawPropertyHandleRow(Objects, Containers, Property, CustomFont, MetaOverride, DisplayLabel);
	}

	bool DrawProperty(UObject* Object, const FProperty& Property, ImFont* CustomFont)
	{
		if (!DrawPropertyRow(Object, Object, Property, CustomFont))
		{
			return false;
		}

		return true;
	}

	// 클래스 계층을 따라 올라가며 각 단계의 프로퍼티를 표시
	static bool DrawObjectProperties(const TArray<UObject*>& Objects, ImFont* CustomFont);

	bool DrawProperties(UObject* Object, ImFont* CustomFont)
	{
		if (!Object)
			return false;
		TArray<UObject*> Objects;
		Objects.Add(Object);
		return DrawObjectProperties(Objects, CustomFont);
	}

	// ---- 선택 수와 무관한 프로퍼티 편집 ----
	TArray<UClass*> GetCommonClassChain(const TArray<UObject*>& Objects)
	{
		TArray<UClass*> Common;
		if (Objects.IsEmpty() || !Objects[0])
		{
			return Common;
		}

		auto BuildChain = [](UClass* Leaf) -> TArray<UClass*>
		{
			TArray<UClass*> Temp;
			for (UClass* C = Leaf; C; C = C->Super)
			{
				Temp.Add(C);
			}
			TArray<UClass*> Result;
			for (auto It = Temp.rbegin(); It != Temp.rend(); ++It)
			{
				Result.Add(*It);
			}
			return Result;
		};

		Common = BuildChain(Objects[0]->GetClass());
		for (int32 i = 1; i < Objects.Num(); ++i)
		{
			if (!Objects[i])
			{
				Common.Empty();
				return Common;
			}
			const TArray<UClass*> Chain = BuildChain(Objects[i]->GetClass());
			int32 MatchLen = 0;
			const int32 Limit = (std::min)(Common.Num(), Chain.Num());
			while (MatchLen < Limit && Common[MatchLen] == Chain[MatchLen])
			{
				++MatchLen;
			}
			while (Common.Num() > MatchLen)
			{
				Common.RemoveAt(Common.Num() - 1);
			}
		}
		return Common;
	}

	static bool DrawPropertyHandleValue(const FPropertyHandle& Handle, const char* Label, ImFont* CustomFont,
	                                    const FPropertyMeta* MetaOverride, const char* DisplayLabel)
	{
		if (!Handle.IsValid())
			return false;
		const FProperty& Property = Handle.GetProperty();
		const TArray<UObject*>& Objects = Handle.GetObjects();
		const TArray<void*>& ValuePtrs = Handle.GetValuePtrs();
		FScopedPropertyTargets Targets(Objects, &Property);
		auto MetaOf = [MetaOverride](const FNumericProperty& Numeric) -> const FPropertyMeta&
		{
			return MetaOverride ? *MetaOverride : Numeric.Meta;
		};
		constexpr float FloatEps = 1e-4f;

		{
			// 단순 타입은 단일·다중 선택 공용 위젯으로 그린다.
			bool bHandled = false;
			const bool bChanged = DrawSimplePropertyWidget(Handle, Label, MetaOverride, bHandled);
			if (bHandled)
				return bChanged;
		}

		if (const FVectorProperty* VecProp = CastField<FVectorProperty>(&Property))
		{
			const FVector& First = VecProp->GetPropertyValue(ValuePtrs[0]);
			float Vals[3] = {First.X, First.Y, First.Z};
			bool Mixed[3] = {false, false, false};
			for (int32 i = 1; i < ValuePtrs.Num(); ++i)
			{
				const FVector& V = VecProp->GetPropertyValue(ValuePtrs[i]);
				if (std::abs(V.X - First.X) > FloatEps)
					Mixed[0] = true;
				if (std::abs(V.Y - First.Y) > FloatEps)
					Mixed[1] = true;
				if (std::abs(V.Z - First.Z) > FloatEps)
					Mixed[2] = true;
			}
			bool AxisChanged[3] = {};
			if (DrawMultiVector3Controller(DisplayLabel ? DisplayLabel : Property.Name.c_str(), Vals, Mixed, AxisChanged, 0.0f, 55.0f, &MetaOf(*VecProp)))
			{
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					FVector& V = VecProp->GetPropertyValue(Ptr);
					if (AxisChanged[0])
						V.X = Vals[0];
					if (AxisChanged[1])
						V.Y = Vals[1];
					if (AxisChanged[2])
						V.Z = Vals[2];
					for (int32 Axis = 0; Axis < 3; ++Axis)
						if (AxisChanged[Axis])
							ClampToMeta(&V.V[Axis], 1, MetaOf(*VecProp));
				}
				return true;
			}
			return false;
		}

		if (const FRotatorProperty* RotProp = CastField<FRotatorProperty>(&Property))
		{
			const FRotator& First = RotProp->GetPropertyValue(ValuePtrs[0]);
			float Vals[3] = {First.Roll, First.Pitch, First.Yaw};
			bool Mixed[3] = {false, false, false};
			for (int32 i = 1; i < ValuePtrs.Num(); ++i)
			{
				const FRotator& R = RotProp->GetPropertyValue(ValuePtrs[i]);
				if (std::abs(R.Roll - First.Roll) > FloatEps)
					Mixed[0] = true;
				if (std::abs(R.Pitch - First.Pitch) > FloatEps)
					Mixed[1] = true;
				if (std::abs(R.Yaw - First.Yaw) > FloatEps)
					Mixed[2] = true;
			}
			bool AxisChanged[3] = {};
			if (DrawMultiVector3Controller(DisplayLabel ? DisplayLabel : Property.Name.c_str(), Vals, Mixed, AxisChanged, 0.0f, 55.0f, &MetaOf(*RotProp)))
			{
				for (int32 Axis = 0; Axis < 3; ++Axis)
					if (AxisChanged[Axis])
						ClampToMeta(&Vals[Axis], 1, MetaOf(*RotProp));
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					FRotator& R = RotProp->GetPropertyValue(Ptr);
					if (AxisChanged[0])
						R.Roll = Vals[0];
					if (AxisChanged[1])
						R.Pitch = Vals[1];
					if (AxisChanged[2])
						R.Yaw = Vals[2];
				}
				return true;
			}
			return false;
		}

		if (const FVector4Property* Vec4Prop = CastField<FVector4Property>(&Property))
		{
			const FVector4& First = Vec4Prop->GetPropertyValue(ValuePtrs[0]);
			bool bMixed = false;
			for (int32 i = 1; i < ValuePtrs.Num(); ++i)
			{
				const FVector4& V = Vec4Prop->GetPropertyValue(ValuePtrs[i]);
				if (std::abs(V.X - First.X) > FloatEps || std::abs(V.Y - First.Y) > FloatEps ||
				    std::abs(V.Z - First.Z) > FloatEps || std::abs(V.W - First.W) > FloatEps)
				{
					bMixed = true;
					break;
				}
			}
			FVector4 Val = First;
			const FDragSettings Drag = GetDragSettings(MetaOf(*Vec4Prop), 0.1f);
			if (ImGui::DragFloat4(Label, &Val.X, Drag.Speed, Drag.Min, Drag.Max, bMixed ? "Multiple Values" : "%.3f"))
			{
				ClampToMeta(&Val.X, 4, MetaOf(*Vec4Prop));
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					Vec4Prop->GetPropertyValue(Ptr) = Val;
				}
				return true;
			}
			return false;
		}

		if (const FColorProperty* ColorProp = CastField<FColorProperty>(&Property))
		{
			const FColor& First = ColorProp->GetPropertyValue(ValuePtrs[0]);
			bool bMixed = false;
			for (int32 i = 1; i < ValuePtrs.Num(); ++i)
			{
				const FColor& C = ColorProp->GetPropertyValue(ValuePtrs[i]);
				if (C.R != First.R || C.G != First.G || C.B != First.B || C.A != First.A)
				{
					bMixed = true;
					break;
				}
			}
			float V[4] = {First.R / 255.f, First.G / 255.f, First.B / 255.f, First.A / 255.f};
			const bool bChanged = ImGui::ColorEdit4(Label, V);
			if (bMixed)
				ImGui::TextDisabled("(Multiple Values)");
			if (bChanged)
			{
				const FColor NewC(
				    uint8(V[0] * 255.f + 0.5f), uint8(V[1] * 255.f + 0.5f),
				    uint8(V[2] * 255.f + 0.5f), uint8(V[3] * 255.f + 0.5f));
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					ColorProp->GetPropertyValue(Ptr) = NewC;
				}
				return true;
			}
			return false;
		}

		if (const FLinearColorProperty* LinColorProp = CastField<FLinearColorProperty>(&Property))
		{
			const FLinearColor& First = LinColorProp->GetPropertyValue(ValuePtrs[0]);
			bool bMixed = false;
			for (int32 i = 1; i < ValuePtrs.Num(); ++i)
			{
				const FLinearColor& C = LinColorProp->GetPropertyValue(ValuePtrs[i]);
				if (std::abs(C.RGBA[0] - First.RGBA[0]) > FloatEps || std::abs(C.RGBA[1] - First.RGBA[1]) > FloatEps ||
				    std::abs(C.RGBA[2] - First.RGBA[2]) > FloatEps || std::abs(C.RGBA[3] - First.RGBA[3]) > FloatEps)
				{
					bMixed = true;
					break;
				}
			}
			FLinearColor Val = First;
			const bool bChanged = ImGui::ColorEdit4(Label, Val.RGBA);
			if (bMixed)
				ImGui::TextDisabled("(Multiple Values)");
			if (bChanged)
			{
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					LinColorProp->GetPropertyValue(Ptr) = Val;
				}
				return true;
			}
			return false;
		}

		if (const FNameProperty* NameProp = CastField<FNameProperty>(&Property))
		{
			FName Value;
			const bool bMixed = Handle.GetValue(Value, [NameProp](void* Ptr)
			                                    { return NameProp->GetPropertyValue(Ptr); }, [](const FName& A, const FName& B)
			                                    { return A == B; }) == FPropertyAccess::MultipleValues;
			char Buffer[256] = {};
			if (!bMixed)
				strncpy_s(Buffer, Value.ToString().c_str(), sizeof(Buffer) - 1);
			if (CustomFont)
				ImGui::PushFont(CustomFont);
			const bool bChanged = ImGui::InputTextWithHint(Label, bMixed ? "Multiple Values (Enter)" : "",
			                                               Buffer, sizeof(Buffer), bMixed ? ImGuiInputTextFlags_EnterReturnsTrue : ImGuiInputTextFlags_None);
			if (CustomFont)
				ImGui::PopFont();
			if (bChanged)
				Handle.SetValue([&](void* Ptr)
				                { NameProp->GetPropertyValue(Ptr) = FName(Buffer); });
			return bChanged;
		}

		if (const FStrProperty* StrProp = CastField<FStrProperty>(&Property))
		{
			const FString& First = StrProp->GetPropertyValue(ValuePtrs[0]);
			bool bMixed = false;
			for (int32 i = 1; i < ValuePtrs.Num(); ++i)
			{
				if (StrProp->GetPropertyValue(ValuePtrs[i]) != First)
				{
					bMixed = true;
					break;
				}
			}
			char Buffer[256] = {};
			if (!bMixed)
			{
				strncpy_s(Buffer, First.c_str(), sizeof(Buffer) - 1);
			}
			if (CustomFont)
				ImGui::PushFont(CustomFont);
			const ImGuiInputTextFlags TextFlags = bMixed ? ImGuiInputTextFlags_EnterReturnsTrue : ImGuiInputTextFlags_None;
			const bool bChanged = ImGui::InputTextWithHint(Label, bMixed ? "Multiple Values (Enter)" : "", Buffer, sizeof(Buffer), TextFlags);
			if (CustomFont)
				ImGui::PopFont();
			if (bChanged)
			{
				const FString NewStr(Buffer);
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					StrProp->GetPropertyValue(Ptr) = NewStr;
				}
				return true;
			}
			return false;
		}

		if (const FTransformProperty* TransformProp = CastField<FTransformProperty>(&Property))
		{
			static TMap<const void*, FRotationConversionCache> RotationCaches;
			const FTransform& First = TransformProp->GetPropertyValue(ValuePtrs[0]);
			const FRotator FirstRot = RotationCaches[ValuePtrs[0]].QuatToRotator(First.Rotation);

			float Loc[3] = {First.Location.X, First.Location.Y, First.Location.Z};
			float Rot[3] = {FirstRot.Roll, FirstRot.Pitch, FirstRot.Yaw};
			float Scale[3] = {First.Scale.X, First.Scale.Y, First.Scale.Z};
			bool LocMixed[3] = {false, false, false};
			bool RotMixed[3] = {false, false, false};
			bool ScaleMixed[3] = {false, false, false};

			for (int32 i = 1; i < ValuePtrs.Num(); ++i)
			{
				const FTransform& T = TransformProp->GetPropertyValue(ValuePtrs[i]);
				const FRotator R = RotationCaches[ValuePtrs[i]].QuatToRotator(T.Rotation);
				if (std::abs(T.Location.X - First.Location.X) > FloatEps)
					LocMixed[0] = true;
				if (std::abs(T.Location.Y - First.Location.Y) > FloatEps)
					LocMixed[1] = true;
				if (std::abs(T.Location.Z - First.Location.Z) > FloatEps)
					LocMixed[2] = true;

				if (std::abs(R.Roll - FirstRot.Roll) > FloatEps)
					RotMixed[0] = true;
				if (std::abs(R.Pitch - FirstRot.Pitch) > FloatEps)
					RotMixed[1] = true;
				if (std::abs(R.Yaw - FirstRot.Yaw) > FloatEps)
					RotMixed[2] = true;

				if (std::abs(T.Scale.X - First.Scale.X) > FloatEps)
					ScaleMixed[0] = true;
				if (std::abs(T.Scale.Y - First.Scale.Y) > FloatEps)
					ScaleMixed[1] = true;
				if (std::abs(T.Scale.Z - First.Scale.Z) > FloatEps)
					ScaleMixed[2] = true;
			}

			ImGui::PushID(Property.Name.c_str());
			bool bChanged = false;
			bool LocChanged[3] = {};
			if (DrawMultiVector3Controller("Location", Loc, LocMixed, LocChanged, 0.0f, 55.0f))
			{
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					FTransform& T = TransformProp->GetPropertyValue(Ptr);
					if (LocChanged[0])
						T.Location.X = Loc[0];
					if (LocChanged[1])
						T.Location.Y = Loc[1];
					if (LocChanged[2])
						T.Location.Z = Loc[2];
				}
				bChanged = true;
			}

			bool RotChanged[3] = {};
			if (DrawMultiVector3Controller("Rotation", Rot, RotMixed, RotChanged, 0.0f, 55.0f))
			{
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					FTransform& T = TransformProp->GetPropertyValue(Ptr);
					FRotationConversionCache& Cache = RotationCaches[Ptr];
					FRotator Euler = Cache.QuatToRotator(T.Rotation);
					if (RotChanged[0])
						Euler.Roll = Rot[0];
					if (RotChanged[1])
						Euler.Pitch = Rot[1];
					if (RotChanged[2])
						Euler.Yaw = Rot[2];
					T.Rotation = Cache.RotatorToQuat(Euler);
				}
				bChanged = true;
			}

			bool ScaleChanged[3] = {};
			if (DrawMultiVector3Controller("Scale", Scale, ScaleMixed, ScaleChanged, 1.0f, 55.0f))
			{
				FScopedPropertyEdit Change;
				for (void* Ptr : ValuePtrs)
				{
					FTransform& T = TransformProp->GetPropertyValue(Ptr);
					if (ScaleChanged[0])
						T.Scale.X = Scale[0];
					if (ScaleChanged[1])
						T.Scale.Y = Scale[1];
					if (ScaleChanged[2])
						T.Scale.Z = Scale[2];
				}
				bChanged = true;
			}
			ImGui::PopID();
			return bChanged;
		}

		if (const FClassProperty* ClassProp = CastField<FClassProperty>(&Property))
			return DrawClassPicker(Label, *ClassProp, ValuePtrs);

		if (const FObjectProperty* ObjectProp = CastField<FObjectProperty>(&Property))
		{
			UObject* First = nullptr;
			const bool bMixed = Handle.GetValue(First, [ObjectProp](void* Ptr)
			                                    { return ObjectProp->GetPropertyValue(Ptr); }, [](UObject* A, UObject* B)
			                                    { return A == B; }) == FPropertyAccess::MultipleValues;
			const UClass* PropertyClass = ObjectProp->PropertyClass;
			auto Assign = [&](UObject* Picked)
			{
				Handle.SetValue([&](void* Ptr)
				                { ObjectProp->GetPropertyValue(Ptr) = Picked; });
			};
			if (PropertyClass == UStaticMesh::StaticClass())
				return DrawMeshPicker(Cast<UStaticMesh>(First), bMixed, [&](UStaticMesh* Picked)
				                      {
					FScopedPropertyEdit Change;
					for (int32 i = 0; i < Objects.Num(); ++i)
					{
						if (auto* Comp = Cast<UStaticMeshComponent>(Objects[i])) Comp->SetStaticMesh(Picked);
						else ObjectProp->GetPropertyValue(ValuePtrs[i]) = Picked;
					} });
			if (PropertyClass == UFont::StaticClass())
				return DrawFontPicker(Cast<UFont>(First), bMixed, [&](UFont* Picked)
				                      {
					FScopedPropertyEdit Change;
					for (int32 i = 0; i < Objects.Num(); ++i)
					{
						if (auto* Comp = Cast<UTextRenderComponent>(Objects[i])) Comp->SetFont(Picked);
						else ObjectProp->GetPropertyValue(ValuePtrs[i]) = Picked;
					} });
			if (PropertyClass == UMaterial::StaticClass())
				return DrawMaterialAssetSlot(Cast<UMaterial>(First), Label, [&](UMaterial* Picked)
				                             { Assign(Picked); }, false, {}, bMixed);
			if (PropertyClass == UPhysicalMaterial::StaticClass())
				return DrawPhysicalMaterialPicker(Cast<UPhysicalMaterial>(First), bMixed, Label,
				                                  [&](UPhysicalMaterial* Picked)
				                                  { Assign(Picked); });
			if (PropertyClass == UParticleSystem::StaticClass())
				return DrawParticleSystemPicker(Cast<UParticleSystem>(First), bMixed, Label, [&](UParticleSystem* Picked)
				                                {
					FScopedPropertyEdit Change;
					for (int32 i = 0; i < Objects.Num(); ++i)
						ApplyParticleTemplate(Objects[i],
						    reinterpret_cast<UParticleSystem**>(&ObjectProp->GetPropertyValue(ValuePtrs[i])), Picked); });
			if (PropertyClass == UTexture2D::StaticClass())
				return DrawTexturePicker(Cast<UTexture2D>(First), Label, [&](UTexture2D* Picked)
				                         { Assign(Picked); }, bMixed);
			ImGui::TextDisabled(bMixed ? "Multiple Values" : "(Object)");
			return false;
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(&Property))
		{
			if (Objects.Num() != 1)
			{
				ImGui::TextDisabled("(Select one object to edit)");
				return false;
			}
			UObject* Object = Objects[0];
			void* ValuePtr = ValuePtrs[0];
			// TArray<T>: 원소 개수와 +/- 버튼을 한 줄에 그리고, 원소를 한 줄(구조체는 접는 트리)씩 그린다.
			// 원소 추가는 기본값으로 만들고, -는 마지막 원소를 지운다.
			if (!ArrayProperty->Inner || !ArrayProperty->GetNumFn || !ArrayProperty->SetNumFn || !ArrayProperty->GetDataFn)
			{
				ImGui::TextDisabled("(Invalid array)");
				return false;
			}
			bool bChanged = false;
			ImGui::PushID(Label);
			ImGui::AlignTextToFramePadding();
			ImGui::Text("%d elements", ArrayProperty->Num(ValuePtr));
			ImGui::SameLine();
			if (ImGui::SmallButton("+"))
			{
				FScopedPropertyEdit Change;
				ArrayProperty->SetNumFn(ValuePtr, ArrayProperty->Num(ValuePtr) + 1);
				bChanged = true;
			}
			ImGui::SameLine();
			ImGui::BeginDisabled(ArrayProperty->Num(ValuePtr) == 0);
			if (ImGui::SmallButton("-"))
			{
				FScopedPropertyEdit Change;
				ArrayProperty->SetNumFn(ValuePtr, ArrayProperty->Num(ValuePtr) - 1);
				bChanged = true;
			}
			ImGui::EndDisabled();

			const bool bStructElement = ArrayProperty->Inner->IsA<FStructProperty>();
			const int32 Count = ArrayProperty->Num(ValuePtr);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				ImGui::PushID(Index);
				void* Element = ArrayProperty->GetElementPtr(ValuePtr, Index);
				char ElementName[16];
				snprintf(ElementName, sizeof(ElementName), "[%d]", Index);
				if (GPropertyGridDepth > 0)
				{
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					if (bStructElement)
					{
						const bool bOpen = DrawPropertyGridTreeLabel(ElementName);
						ImGui::TableSetColumnIndex(1);
						if (bOpen)
						{
							++GStructIndentLevel;
							bChanged |= DrawPropertyValue(Object, *ArrayProperty->Inner, Element, "##Element", CustomFont);
							--GStructIndentLevel;
						}
					}
					else
					{
						DrawPropertyGridLabel(ElementName);
						ImGui::TableSetColumnIndex(1);
						ImGui::SetNextItemWidth(-1.0f);
						bChanged |= DrawPropertyValue(Object, *ArrayProperty->Inner, Element, "##Element", CustomFont);
					}
				}
				else
				{
					// 테이블 바깥 폴백: 이름 한 줄 아래에 값을 그린다.
					ImGui::TextUnformatted(ElementName);
					ImGui::SetNextItemWidth(-1.0f);
					bChanged |= DrawPropertyValue(Object, *ArrayProperty->Inner, Element, "##Element", CustomFont);
				}
				ImGui::PopID();
			}
			ImGui::PopID();
			return bChanged;
		}

		if (const FStructProperty* StructProp = CastField<FStructProperty>(&Property))
		{
			const bool bUsePlainIndent = (GPropertyGridDepth == 0);
			if (bUsePlainIndent)
			{
				ImGui::Indent();
			}
			ImGui::PushID(Label);

			// 기존 단일 객체용 커스터마이즈는 한 객체일 때만 호출한다.
			if (Objects.Num() == 1)
			{
				if (const auto* Drawer = GetStructDrawers().Find(StructProp->Struct))
				{
					const bool bChanged = (*Drawer)(Objects[0], ValuePtrs[0], *StructProp->Struct, StructProp->Meta, CustomFont);
					ImGui::PopID();
					if (bUsePlainIndent)
						ImGui::Unindent();
					return bChanged;
				}
			}

			TArray<const UStruct*> StructChain;
			for (const UStruct* Struct = StructProp->Struct; Struct; Struct = Struct->GetSuperStruct())
			{
				StructChain.Add(Struct);
			}

			bool bChanged = false;
			for (auto It = StructChain.rbegin(); It != StructChain.rend(); ++It)
			{
				for (const FProperty* Member : (*It)->GetProperties())
				{
					if (!Member->HasAnyFlags(CPF_Edit))
						continue;
					const bool bReadOnly = Member->HasAnyFlags(CPF_EditConst);
					if (bReadOnly)
						ImGui::BeginDisabled();
					bChanged |= DrawMultiPropertyRow(Objects, ValuePtrs, *Member, CustomFont);
					if (bReadOnly)
						ImGui::EndDisabled();
				}
			}

			ImGui::PopID();
			if (bUsePlainIndent)
			{
				ImGui::Unindent();
			}
			return bChanged;
		}

		ImGui::TextDisabled("(Unsupported %s)", Property.GetClass()->GetName());
		return false;
	}

	bool DrawMultiPropertyValue(const TArray<UObject*>& Objects, const TArray<void*>& ValuePtrs,
	                            const FProperty& Property, const char* Label, ImFont* CustomFont)
	{
		return DrawPropertyHandleValue(FPropertyHandle(Property, Objects, ValuePtrs), Label, CustomFont);
	}

	bool DrawMultiPropertyRow(const TArray<UObject*>& Objects, const TArray<void*>& Containers,
	                          const FProperty& Property, ImFont* CustomFont)
	{
		return DrawPropertyHandleRow(Objects, Containers, Property, CustomFont);
	}

	static bool DrawPropertyHandleRow(const TArray<UObject*>& Objects, const TArray<void*>& Containers,
	                                  const FProperty& Property, ImFont* CustomFont,
	                                  const FPropertyMeta* MetaOverride, const char* DisplayLabel)
	{
		if (Objects.IsEmpty() || Objects.Num() != Containers.Num())
			return false;
		for (int32 I = 0; I < Objects.Num(); ++I)
		{
			if (!Objects[I] || !Containers[I])
				return false;
			if (Containers[I] == Objects[I] && !ShouldShowEditorProperty(Objects[I], Property))
				return false;
		}
		TArray<void*> ValuePtrs;
		ValuePtrs.Reserve(Containers.Num());
		for (void* Container : Containers)
		{
			ValuePtrs.Add(Property.ContainerPtrToValuePtr(Container));
		}

		const FString Label = "##" + Property.Name;
		const char* DisplayName = DisplayLabel ? DisplayLabel : Property.Name.c_str();
		const FPropertyHandle Handle(Property, Objects, ValuePtrs);
		const bool bUsesFullWidthController = Property.IsA<FVectorProperty>() || Property.IsA<FRotatorProperty>();

		if (GPropertyGridDepth > 0)
		{
			if (bUsesFullWidthController)
			{
				return DrawPropertyHandleValue(Handle, Label.c_str(), CustomFont, MetaOverride, DisplayName);
			}
			if (Property.IsA<FTransformProperty>())
			{
				if (Property.Name != "Transform" || GStructIndentLevel > 0)
				{
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					DrawPropertyGridLabel(DisplayName);
					ImGui::TableSetColumnIndex(1);
					++GStructIndentLevel;
					const bool bChanged = DrawPropertyHandleValue(Handle, Label.c_str(), CustomFont, MetaOverride, DisplayName);
					--GStructIndentLevel;
					return bChanged;
				}
				return DrawPropertyHandleValue(Handle, Label.c_str(), CustomFont, MetaOverride, DisplayName);
			}
			if (Property.IsA<FStructProperty>() || Property.IsA<FArrayProperty>())
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				const bool bOpen = DrawPropertyGridTreeLabel(DisplayName);
				ImGui::TableSetColumnIndex(1);
				if (!bOpen)
				{
					return false;
				}
				++GStructIndentLevel;
				const bool bChanged = DrawPropertyHandleValue(Handle, Label.c_str(), CustomFont, MetaOverride, DisplayName);
				--GStructIndentLevel;
				return bChanged;
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DrawPropertyGridLabel(DisplayName);
			ImGui::TableSetColumnIndex(1);
			ImGui::SetNextItemWidth(-1.0f);
			return DrawPropertyHandleValue(Handle, Label.c_str(), CustomFont, MetaOverride, DisplayName);
		}

		if (!bUsesFullWidthController)
		{
			const float StartX = ImGui::GetCursorPosX();
			const float AvailableWidth = ImGui::GetContentRegionAvail().x;
			const float LabelWidth = AvailableWidth * GDetailsNameColumnRatio;
			const bool bInline = !Property.IsA<FTransformProperty>() && !Property.IsA<FStructProperty>() && !Property.IsA<FArrayProperty>() && AvailableWidth >= EditorStyle::Scale(260.0f) && ImGui::CalcTextSize(DisplayName).x < LabelWidth;

			ImGui::AlignTextToFramePadding();
			ImGui::TextWrapped("%s", DisplayName);
			if (bInline)
			{
				ImGui::SameLine();
				ImGui::SetCursorPosX(StartX + LabelWidth);
			}
			ImGui::SetNextItemWidth(-1.0f);
		}

		return DrawPropertyHandleValue(Handle, Label.c_str(), CustomFont, MetaOverride, DisplayName);
	}

	void DrawMultiProperties(const TArray<UObject*>& Objects, ImFont* CustomFont)
	{
		DrawObjectProperties(Objects, CustomFont);
	}

	static bool DrawObjectProperties(const TArray<UObject*>& Objects, ImFont* CustomFont)
	{
		if (Objects.IsEmpty())
		{
			return false;
		}

		bool bAnyChanged = false;
		const TArray<UClass*> CommonChain = GetCommonClassChain(Objects);
		for (UClass* Class : CommonChain)
		{
			bool bHasVisibleProperty = false;
			for (const FProperty* Property : Class->GetProperties())
			{
				if (ShouldShowEditorProperty(Objects, *Property))
				{
					bHasVisibleProperty = true;
					break;
				}
			}
			if (!bHasVisibleProperty)
				continue;

			ImGui::PushID(Class->Name.c_str());
			if (ImGui::CollapsingHeader(Class->Name.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
			{
				if (BeginPropertyGridTable("CategoryProperties"))
				{
					TArray<void*> Containers;
					Containers.Reserve(Objects.Num());
					for (UObject* Obj : Objects)
					{
						Containers.Add(Obj);
					}

					for (const FProperty* Property : Class->GetProperties())
					{
						if (!ShouldShowEditorProperty(Objects, *Property))
							continue;
						bool bReadOnly = false;
						for (auto* Object : Objects)
							bReadOnly |= IsEditorPropertyReadOnly(Object, *Property);
						if (bReadOnly)
							ImGui::BeginDisabled();
						if (DrawPropertyHandleRow(Objects, Containers, *Property, CustomFont))
						{
							bAnyChanged = true;
						}
						if (bReadOnly)
							ImGui::EndDisabled();
					}
					EndPropertyGridTable();
				}
			}
			ImGui::PopID();
		}
		return bAnyChanged;
	}
}

using namespace DetailsPrivate;

namespace FPropertyEditor
{
	void RegisterStructDrawer(const UScriptStruct* Struct, FStructDrawer Drawer)
	{
		if (Struct && Drawer)
		{
			GetStructDrawers().Add(Struct, Drawer);
		}
	}

	bool BeginPropertyGrid(const char* TableId)
	{
		return BeginPropertyGridTable(TableId);
	}

	void EndPropertyGrid()
	{
		EndPropertyGridTable();
	}

	void SetAssetSlotCallbacks(FAssetSlotCallbacks Callbacks)
	{
		GetAssetSlotCallbacks() = std::move(Callbacks);
	}

	bool DrawStructMember(UObject* Owner, void* StructPtr, const UScriptStruct& Struct, const char* MemberName,
	                      ImFont* CustomFont, const FPropertyMeta* MetaOverride, const char* DisplayLabel)
	{
		const FProperty* Member = Struct.FindPropertyByName(MemberName);
		if (!Member)
		{
			ImGui::TextDisabled("(Missing %s)", MemberName);
			return false;
		}

		const bool bReadOnly = Member->HasAnyFlags(CPF_EditConst);
		if (bReadOnly)
			ImGui::BeginDisabled();
		const FPropertyMeta* EffectiveMeta = (MetaOverride && MetaOverride->IsSet()) ? MetaOverride : nullptr;
		const bool bChanged = DrawPropertyRow(Owner, StructPtr, *Member, CustomFont, EffectiveMeta, DisplayLabel);
		if (bReadOnly)
			ImGui::EndDisabled();
		return bChanged;
	}

	bool DrawProperty(UObject* Object, const FProperty& Property, ImFont* CustomFont)
	{
		return DetailsPrivate::DrawProperty(Object, Property, CustomFont);
	}

	bool DrawObjectProperties(UObject* Object, ImFont* CustomFont)
	{
		return DrawProperties(Object, CustomFont);
	}

	bool DrawVector3(const char* Label, float* Values, float ResetValue)
	{
		return DrawVector3Controller(Label, Values, ResetValue, 55.0f);
	}

	bool DrawRotator(const char* Label, FRotator& Rotator)
	{
		return DrawRotatorAsXYZ(Label, Rotator);
	}

	bool DrawCollisionSettings(UObject* Owner, FBodyInstance& Body, bool bReadOnly, ImFont* CustomFont)
	{
		const UScriptStruct& Struct = *FBodyInstance::StaticStruct();
		bool bChanged = false;
		ImGui::PushID("CollisionSettings");
		ImGui::BeginDisabled(bReadOnly);

		// ---- Collision Presets ----
		const bool bCustom = Body.IsCustomCollisionProfile();
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		DrawPropertyGridLabel("Collision Presets");
		ImGui::TableSetColumnIndex(1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		const FString Current = bCustom ? FString("Custom...") : Body.CollisionProfileName.ToString();
		if (ImGui::BeginCombo("##CollisionPreset", Current.c_str(), ImGuiComboFlags_HeightLarge))
		{
			if (ImGui::Selectable("Custom...", bCustom))
			{
				FScopedPropertyEdit Change;
				Body.SetCollisionProfileName(UCollisionProfile::CustomCollisionProfileName());
				bChanged = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("현재 값을 그대로 두고 직접 편집한다");
			ImGui::Separator();
			for (const FCollisionResponseTemplate& Template : UCollisionProfile::GetProfiles())
			{
				const FString Name = Template.Name.ToString();
				if (ImGui::Selectable(Name.c_str(), !bCustom && Body.CollisionProfileName == Template.Name))
				{
					FScopedPropertyEdit Change;
					Body.SetCollisionProfileName(Template.Name);
					bChanged = true;
				}
				if (ImGui::IsItemHovered() && !Template.HelpMessage.empty())
					ImGui::SetTooltip("%s", Template.HelpMessage.c_str());
			}
			ImGui::EndCombo();
		}

		// ---- 프리셋이 정하는 값: Custom일 때만 편집한다 (UE와 같다) ----
		ImGui::BeginDisabled(!bCustom);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, &Body, Struct, "CollisionEnabled", CustomFont);
		bChanged |= FPropertyEditor::DrawStructMember(Owner, &Body, Struct, "ObjectType", CustomFont);
		ImGui::EndDisabled();

		// ---- Collision Responses: 접힌 표 ----
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		if (GStructIndentLevel > 0)
		{
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + static_cast<float>(GStructIndentLevel) * EditorStyle::Scale(12.0f));
		}
		ImGui::AlignTextToFramePadding();
		const bool bOpen = ImGui::TreeNodeEx("Collision Responses", ImGuiTreeNodeFlags_SpanAvailWidth);
		ImGui::TableSetColumnIndex(1);
		const float StartX = ImGui::GetCursorPosX();
		const float Column = std::max(1.0f, ImGui::GetContentRegionAvail().x / 3.0f);
		const char* Headers[] = {"Ignore", "Overlap", "Block"};
		for (int32 Index = 0; Index < 3; ++Index)
		{
			if (Index > 0)
				ImGui::SameLine();
			ImGui::SetCursorPosX(StartX + Column * Index + (Column - ImGui::CalcTextSize(Headers[Index]).x) * 0.5f);
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("%s", Headers[Index]);
		}
		if (bOpen)
		{
			ImGui::BeginDisabled(!bCustom);
			const float Radio = ImGui::GetFrameHeight();
			auto DrawRadios = [&](ECollisionResponse CurrentResponse, bool bMixed) -> int32
			{
				int32 Picked = -1;
				for (int32 Index = 0; Index < 3; ++Index)
				{
					if (Index > 0)
						ImGui::SameLine();
					ImGui::SetCursorPosX(StartX + Column * Index + (Column - Radio) * 0.5f);
					ImGui::PushID(Index);
					if (ImGui::RadioButton("##Response", !bMixed && static_cast<int32>(CurrentResponse) == Index))
						Picked = Index;
					ImGui::PopID();
				}
				return Picked;
			};
			// 첫 줄: 전체 채널을 한 번에
			bool bMixed = false;
			const ECollisionResponse First = Body.CollisionResponses.GetResponse(static_cast<ECollisionChannel>(0));
			for (int32 Channel = 1; Channel < static_cast<int32>(ECC_MAX); ++Channel)
				bMixed |= Body.CollisionResponses.GetResponse(static_cast<ECollisionChannel>(Channel)) != First;
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			DrawPropertyGridLabel("    (모든 채널)");
			ImGui::TableSetColumnIndex(1);
			ImGui::PushID("All");
			if (const int32 Picked = DrawRadios(First, bMixed); Picked >= 0)
			{
				FScopedPropertyEdit Change;
				Body.SetResponseToAllChannels(static_cast<ECollisionResponse>(Picked));
				bChanged = true;
			}
			ImGui::PopID();
			for (int32 Channel = 0; Channel < static_cast<int32>(ECC_MAX); ++Channel)
			{
				const ECollisionChannel Typed = static_cast<ECollisionChannel>(Channel);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				DrawPropertyGridLabel((FString("    ") + UCollisionProfile::GetChannelDisplayName(Typed)).c_str());
				ImGui::TableSetColumnIndex(1);
				ImGui::PushID(Channel);
				if (const int32 Picked = DrawRadios(Body.CollisionResponses.GetResponse(Typed), false); Picked >= 0)
				{
					FScopedPropertyEdit Change;
					Body.SetResponseToChannel(Typed, static_cast<ECollisionResponse>(Picked));
					bChanged = true;
				}
				ImGui::PopID();
			}
			ImGui::EndDisabled();
			ImGui::TreePop();
		}
		ImGui::EndDisabled();
		ImGui::PopID();
		return bChanged;
	}
}
