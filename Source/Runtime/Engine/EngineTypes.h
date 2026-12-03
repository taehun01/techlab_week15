#pragma once

#include "Core/EngineString.h"
#include "Core/NameTypes.h"

// 레벨 이동 요청에 쓰이는 구조체. 언리얼 FURL에서 맵과 도착 지점만 쓴다.
struct FURL
{
	FString Map;
	FName Portal; // 도착할 PlayerStart의 태그. None이면 기본 시작 지점을 쓴다.
};

enum class EWorldType : uint8
{
	None,
	Game,
	Editor,
	PIE,
	EditorPreview,
};
