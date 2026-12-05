#pragma once

#include <string>

#include "Core/Types.h"
#include "Core/EngineString.h"
#include "Render/SceneRenderOptions.h"

// 플레이어가 게임 안 설정 화면에서 바꾸는 값. Saved/GameUserSettings.ini에 저장하고,
// 시작할 때 DefaultGame.ini 위에 덮어쓴다 (UE GameUserSettings와 같은 역할).
struct FGameUserSettings
{
	static constexpr const char* Path = "Saved/GameUserSettings.ini"; // 프로젝트 폴더 기준

	uint32 Width = 1600;      // 창 모드 해상도. 전체화면이어도 기억해 둔다.
	uint32 Height = 900;
	bool bFullscreen = false; // 테두리 없는 전체화면 (모니터 해상도)
	float MasterVolume = 1.0f;

	// 파일이 없으면 false를 돌려주고 Out은 건드리지 않는다.
	static bool Load(FGameUserSettings& Out);
	void Save() const;
};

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
	float MasterVolume = 1.0f; // GameUserSettings.ini에서만 온다

	FSceneRenderOptions RenderOptions;

	FGameSettings()
	{
		RenderOptions.DirectionalShadowMapSize = 1024;
		RenderOptions.PointShadowMapSize = 512;
		RenderOptions.SpotShadowMapSize = 512;
	}

	static FGameSettings Load(const FString& Path);
};
