#pragma once

// DetailsPanel 내부 공용 선언. 프로퍼티 표, 에셋 슬롯, 컴포넌트 커스터마이즈, 값 그리기를
// 파일별로 나눴고(UE PropertyEditor 모듈의 구성), 이 헤더로 서로의 함수를 부른다. 에디터 밖에서는 쓰지 않는다.

#include "EnginePCH.h"
#include "Physics/PhysicalMaterial.h"
#include "Editor/KurisuEd/EditorHierarchy.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/Details/DetailsPanel.h"
#include "Editor/Details/PropertyEditor.h"
#include "Core/Misc/Paths.h"

#include <filesystem>

#include "imgui_internal.h"
#include "Editor/KurisuEd/EditorDragDrop.h"
#include "Editor/Viewports/ViewportToolbarWidgets.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Components/SpotLightComponent.h"
#include "Editor/EditorUI/ImGuiRenderer.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/AmbientLightComponent.h"

#include "Components/RotatingMovementComponent.h"
#include "Components/ScriptComponent.h"
#include <commdlg.h>
#include "Components/ProjectileMovementComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Particles/ParticleSystem.h"
#include "Particles/ParticleSystemFile.h"

#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceFile.h"
#include "Animation/AnimBlueprintFile.h"
#include <algorithm>
#include <vector>

#include "Asset/AssetManager.h"
#include "Asset/AssetUtils.h"
#include "Render/Material.h"
#include "Render/MaterialFile.h"
#include "Render/Texture2D.h"
#include "Render/SkeletalMesh.h"
#include "Text/Font.h"
#include "Collision/CollisionProfile.h"
#include "UObject/UObjectIterator.h"
#include "GameFramework/Actor.h"
#include "Core/EngineLog.h"

#include "Editor/KurisuEd/EditorFileUtils.h"
#include "Editor/KurisuEd/EditorUndo.h"
#include "Script/LuaScriptManager.h"

namespace DetailsPrivate
{
	struct FPropertyGridTableState
	{
		ImGuiTable* Table = nullptr;
		ImGuiID DividerId = 0;
		bool bOpen = false;
	};

	struct FDragSettings
	{
		float Speed;
		float Min;
		float Max;
	};

	// 디테일 패널이 고를 수 있는 샘플러. 콤보 줄 번호와 ESamplerState 값이 다르므로 표로 바꾼다.
	// .mat이나 Material Editor가 정한 값이 표에 없으면(ShadowComparison 등) 콤보에 "Custom"으로 보인다.
	constexpr const char* SamplerComboNames[] = {"Linear Clamp", "Linear Wrap", "Point Clamp", "Linear Wrap U / Clamp V"};

	constexpr ESamplerState SamplerComboValues[] = {ESamplerState::LinearClamp, ESamplerState::LinearWrap, ESamplerState::PointClamp,
	                                                ESamplerState::LinearWrapUClampV};

	extern float GDetailsNameColumnRatio;
	extern int32 GPropertyGridDepth;
	extern int32 GStructIndentLevel;
	extern TArray<FPropertyGridTableState> GPropertyGridTableStack;

	void DrawPropertyGridLabel(const char* LabelText);

	bool DrawPropertyGridTreeLabel(const char* LabelText);

	bool BeginPropertyGridTable(const char* TableId);

	void EndPropertyGridTable();

	FDragSettings GetDragSettings(const FPropertyMeta& Meta, float DefaultSpeed);

	FString TruncateTextToWidth(const FString& Text, float MaxWidth);

	void DrawComponentClassSuffix(
	    const FString& DisplayedLabel,
	    const FString& FullLabel,
	    const char* ClassRawName,
	    const ImVec2& RowStart,
	    float RowWidth,
	    bool bRowHovered);

	int32 ToIntBound(float Value);

	void ClampToMeta(float* Values, int32 Count, const FPropertyMeta& Meta);

	bool PickScriptFile(bool bCreate, const FString& DefaultName, fs::path& OutFile);

	FString PickScriptPath(bool bCreate, AActor* Actor);

	void DrawScriptSlot(UScriptComponent* Script, ImFont* CustomFont);

	bool DrawAxisControl(const FString& _label, float& _value, float _speed, float _minValue, float _maxValue, float _resetValue, ImU32 Color);

	bool DrawVector3Controller(const FString& _label, float* _values, float _resetValue, float _columnWidth);

	bool DrawRotatorAsXYZ(const FString& _label, FRotator& _rotator);

	bool DrawTextureSlot(UMaterial** MaterialPtr, int32 SlotIndex);

	FString GetAssetDisplayName(const FString& Path);

	bool DrawFontPicker(UFont* Current, bool bMixed, const std::function<void(UFont*)>& OnPick);

	void DrawSkeletalMeshSlot(USkinnedMeshComponent* Component);

	void DrawAnimBlueprintSlot(USkeletalMeshComponent* Component);

	void DrawAnimationSlot(USkeletalMeshComponent* Component);

	FPropertyEditor::FAssetSlotCallbacks& GetAssetSlotCallbacks();

	bool IsPickableStaticMesh(const FString& Path);

	UStaticMesh* LoadStaticMeshForSlot(const FString& Path);

	FString ToLowerCopy(FString Text);

	bool DrawMeshPicker(UStaticMesh* Current, bool bMixed, const std::function<void(UStaticMesh*)>& OnPick);

	bool DrawPhysicalMaterialPicker(UPhysicalMaterial* Current, bool bMixed, const char* Id, const std::function<void(UPhysicalMaterial*)>& OnPick);

	bool DrawParticleSystemPicker(UParticleSystem* Current, bool bMixed, const char* Id, const std::function<void(UParticleSystem*)>& OnPick);

	void ApplyParticleTemplate(UObject* Owner, UParticleSystem** TemplatePtr, UParticleSystem* NewTemplate);

	bool DrawParticleSystemSlot(UObject* Owner, UParticleSystem** TemplatePtr);

	UMaterial* EnsureMaterialOverride(UMeshComponent* MeshComponent, int32 Slot, UMaterial* Effective, UMaterial* Override);

	bool SetMaterialTexture(UMeshComponent* MeshComponent, int32 MaterialSlot, int32 TextureSlot, UTexture2D* Texture, UMaterial*& Effective, UMaterial*& Override);

	bool DrawTexturePicker(UTexture2D* Current, const char* Label,
	                       const std::function<void(UTexture2D*)>& OnPick, bool bMixed = false);

	void DrawMaterialTextureSlot(UMeshComponent* MeshComponent, int32 MaterialSlot, int32 TextureSlot, const char* Label, UMaterial*& Effective, UMaterial*& Override);

	FString GetMaterialDisplayName(const UMaterial* Material);

	bool DrawMaterialAssetSlot(UMaterial* Current, const char* Id, const std::function<void(UMaterial*)>& OnPick,
	                           bool bShowReset = false, const std::function<void()>& OnReset = {}, bool bMixed = false);

	const char* GetSamplerComboName(ESamplerState State);

	void DrawMaterialSlots(UMeshComponent* MeshComponent);

	uint32 ToUIntBound(float Value);

	TMap<const UScriptStruct*, FPropertyEditor::FStructDrawer>& GetStructDrawers();

	bool DrawClassPicker(const char* Label, const FClassProperty& Property, const TArray<void*>& ValuePtrs);

	bool DrawPropertyValue(UObject* Object, const FProperty& Property, void* ValuePtr, const char* Label, ImFont* CustomFont, const FPropertyMeta* MetaOverride = nullptr);

	bool ShouldShowEditorProperty(UObject* Object, const FProperty& Property);

	bool IsEditorPropertyReadOnly(UObject* Object, const FProperty& Property);

	bool ShouldShowEditorProperty(const TArray<UObject*>& Objects, const FProperty& Property);

	bool DrawPropertyRow(UObject* Object, void* Container, const FProperty& Property, ImFont* CustomFont,
	                     const FPropertyMeta* MetaOverride = nullptr, const char* DisplayLabel = nullptr);

	bool DrawProperty(UObject* Object, const FProperty& Property, ImFont* CustomFont);

	bool DrawProperties(UObject* Object, ImFont* CustomFont);

	void DrawActorHeader(AActor* Actor, UActorComponent*& OutSelectedComponent, FEditorUndoHistory* UndoHistory);

	TArray<UClass*> GetCommonClassChain(const TArray<UObject*>& Objects);

	bool DrawMultiAxisControl(
	    const FString& Label,
	    float& Value,
	    bool bMixed,
	    float Speed,
	    float MinValue,
	    float MaxValue,
	    float ResetValue,
	    ImU32 Color);

	bool DrawMultiVector3Controller(
	    const FString& Label,
	    float Values[3],
	    const bool Mixed[3],
	    bool OutAxisChanged[3],
	    float ResetValue,
	    float ColumnWidth,
	    const FPropertyMeta* Meta = nullptr);

	bool DrawMultiPropertyValue(
	    const TArray<UObject*>& Objects,
	    const TArray<void*>& ValuePtrs,
	    const FProperty& Property,
	    const char* Label,
	    ImFont* CustomFont);

	bool DrawMultiPropertyRow(
	    const TArray<UObject*>& Objects,
	    const TArray<void*>& Containers,
	    const FProperty& Property,
	    ImFont* CustomFont);

	void DrawMultiProperties(const TArray<UObject*>& Objects, ImFont* CustomFont);

	void DrawMultiSkeletalMeshSlot(const TArray<USkinnedMeshComponent*>& Comps);

	void DrawMultiMaterialSlots(const TArray<UMeshComponent*>& MeshComps, int32 NumSlots);

	void RegisterPhotoPuzzleDetailCustomizations();
}
