#include "EnginePCH.h"
#include "Editor/Details/DetailCustomization.h"
#include "Editor/Details/PropertyEditSession.h"
#include "UObject/Object.h"
#include "UObject/Class.h"

#include <memory>

namespace
{
	struct FClassLayout
	{
		const UClass* Class = nullptr;
		std::unique_ptr<IDetailCustomization> Customization;
	};

	TArray<FClassLayout>& GetLayouts()
	{
		static TArray<FClassLayout> Layouts;
		return Layouts;
	}
}

namespace FDetailCustomizationRegistry
{
	void RegisterCustomClassLayout(const UClass* Class, std::unique_ptr<IDetailCustomization> Customization)
	{
		if (!Class || !Customization)
			return;
		GetLayouts().Add({Class, std::move(Customization)});
	}

	void CustomizeDetails(UObject* Object, ImFont* CustomFont)
	{
		if (!Object)
			return;
		TArray<UObject*> Objects;
		Objects.Add(Object);
		CustomizeMultiDetails(Objects, CustomFont);
	}

	void CustomizeMultiDetails(const TArray<UObject*>& Objects, ImFont* CustomFont)
	{
		if (Objects.IsEmpty())
			return;
		FScopedPropertyTargets Targets(Objects);
		for (FClassLayout& Layout : GetLayouts())
		{
			bool bAll = true;
			for (UObject* Object : Objects)
				bAll = bAll && Object && Object->IsA(Layout.Class);
			if (bAll)
				Layout.Customization->CustomizeDetails(Objects, CustomFont);
		}
	}
}
