#pragma once

#include <string>

#include "Core/Types.h"
#include "Core/EngineString.h"
#include "Render/SceneRenderOptions.h"

// 패키징된 게임의 실행 설정. Config/DefaultGame.ini에서 읽고, 파일이나 항목이 없으면 기본값을 쓴다.
struct FGameSettings
{
	FString StartupMap = "Content/Scenes/Main.scene"; // [Game] GameDefaultMap
	// WorldSettings에 GameMode가 없는 맵이 쓸 GameMode 클래스 이름 (UE GameMapsSettings::GlobalDefaultGameMode).
	// 예: AKurisuGameMode. 미지정 시 엔진 기본 GameModeBase를 사용한다.
	FString GlobalDefaultGameMode = "AGameModeBase"; // [Game] GlobalDefaultGameMode

	std::wstring WindowTitle = L"Kurisu Engine";
	uint32 Width = 1600;
	uint32 Height = 900;
	bool bBorderless = false;
	bool bVSync = true;

	FSceneRenderOptions RenderOptions;

	FGameSettings()
	{
		RenderOptions.DirectionalShadowMapSize = 1024;
		RenderOptions.PointShadowMapSize = 512;
		RenderOptions.SpotShadowMapSize = 512;
	}

	static FGameSettings Load(const FString& Path);
};
