#pragma once

#include "Containers/Array.h"
#include "Core/Types.h"

#include <functional>
#include <memory>

class UObject;
class UClass;
struct ImFont;

// 특정 클래스의 디테일 화면에 기본 프로퍼티 목록 외의 섹션을 덧붙인다 (UE의 IDetailCustomization).
// 디테일 패널은 클래스를 몰라도 되고, 새 컴포넌트의 전용 UI는 등록만 하면 나타난다.
class IDetailCustomization
{
public:
	virtual ~IDetailCustomization() = default;

	// 선택 개수와 무관한 진입점. setter 변경은 FScopedPropertyEdit 범위에서 수행한다.
	virtual void CustomizeDetails(const TArray<UObject*>& Objects, ImFont* CustomFont) = 0;
};

// 클래스별 커스터마이즈 등록부 (UE FPropertyEditorModule::RegisterCustomClassLayout).
namespace FDetailCustomizationRegistry
{
	// Class와 그 파생 클래스에 적용된다. 같은 객체에 여러 개가 맞으면 등록한 순서대로 그린다.
	void RegisterCustomClassLayout(const UClass* Class, std::unique_ptr<IDetailCustomization> Customization);

	// 기본 프로퍼티 목록 다음에 부른다.
	void CustomizeDetails(UObject* Object, ImFont* CustomFont);
	// 모든 객체가 등록 클래스에 해당할 때만 그린다.
	void CustomizeMultiDetails(const TArray<UObject*>& Objects, ImFont* CustomFont);

	// 에디터 기본 커스터마이즈(스크립트, 스켈레탈 메시, 머티리얼 슬롯, 물리 바디)를 한 번 등록한다.
	void RegisterDefaultCustomizations();
}
