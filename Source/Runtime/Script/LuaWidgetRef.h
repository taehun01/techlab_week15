#pragma once

#include "UI/Widget.h"
#include "UObject/WeakObjectPtr.h"

// Lua가 들고 있는 위젯 핸들. 위젯이 지워지면 Get()이 nullptr이 된다.
struct FLuaWidgetRef
{
	TWeakObjectPtr<UWidget> Widget;

	static FLuaWidgetRef Make(UWidget* W)
	{
		FLuaWidgetRef Ref;
		Ref.Widget = W;
		return Ref;
	}

	UWidget* Get() const { return Widget.Get(); }
};

template <typename T>
T& DerefWidget(const FLuaWidgetRef& Ref)
{
	T* W = Cast<T>(Ref.Get());
	if (!W)
		throw sol::error("Widget is destroyed or is not a " + T::StaticClass()->Name);
	return *W;
}
