#pragma once

#include "Core/Types.h"

class UWorld;

namespace PhotoAudio
{
	enum class EEvent : uint8
	{
		MenuClick,
		Count,
	};

	float PlayOneShot(const UWorld* World, EEvent Event);
}
