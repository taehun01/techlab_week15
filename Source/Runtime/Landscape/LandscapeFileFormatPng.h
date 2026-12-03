#pragma once

#include "Core/EngineString.h"

struct FLandscapeHeightfieldData;

namespace LandscapeFileFormatPng
{
	// 16비트 그레이스케일 PNG를 FLandscapeHeightfieldData로 변환하는 함수
	// 형식이나 디코딩 검사에 실패하면 기존 OutHeightfield 보존
	bool Import(const FString& Filename, FLandscapeHeightfieldData& OutHeightfield);
}