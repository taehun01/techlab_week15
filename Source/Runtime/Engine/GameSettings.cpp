#include "EnginePCH.h"
#include "Engine/GameSettings.h"

#include "Core/ConfigFile.h"

namespace
{
	// 창 제목에 한글을 쓸 수 있게 UTF-8을 UTF-16으로 바꾼다.
	std::wstring Utf8ToWide(const FString& Utf8)
	{
		if (Utf8.empty())
			return {};
		const int Length = MultiByteToWideChar(CP_UTF8, 0, Utf8.data(), static_cast<int>(Utf8.size()), nullptr, 0);
		std::wstring Wide(Length, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, Utf8.data(), static_cast<int>(Utf8.size()), Wide.data(), Length);
		return Wide;
	}

	// 문자열 값은 editor.ini가 저장하는 표기와 같다.
	ELightingModel ParseLightingModel(const FString& Name, ELightingModel Fallback)
	{
		if (Name == "Gouraud")
			return ELightingModel::Gouraud;
		if (Name == "Lambert")
			return ELightingModel::Lambert;
		if (Name == "Phong")
			return ELightingModel::Phong;
		if (Name == "Unlit")
			return ELightingModel::Unlit;
		return Fallback;
	}

	ELightCullingMode ParseLightCullingMode(const FString& Name, ELightCullingMode Fallback)
	{
		if (Name == "Off")
			return ELightCullingMode::Off;
		if (Name == "Tiled")
			return ELightCullingMode::Tiled;
		return Fallback;
	}
}

FGameSettings FGameSettings::Load(const FString& Path)
{
	FGameSettings Settings;
	FConfigFile Config;
	if (!Config.Load(Path))
	{
		KRS_LOG(Warning, "Game config not found: {}. Using defaults.", Path);
		return Settings;
	}

	Settings.StartupMap = Config.GetString("Game", "GameDefaultMap", Settings.StartupMap);
	Settings.GlobalDefaultGameMode = Config.GetString("Game", "GlobalDefaultGameMode", Settings.GlobalDefaultGameMode);

	// 음수는 잘못된 값으로 보고 기본값을 쓴다. 0은 주 모니터 해상도라는 뜻이라 허용한다.
	const auto GetUInt = [&Config](const char* Section, const char* Key, uint32 Default, bool bAllowZero)
	{
		const int32 Value = Config.GetInt(Section, Key, static_cast<int32>(Default));
		return (Value > 0 || (bAllowZero && Value == 0)) ? static_cast<uint32>(Value) : Default;
	};

	Settings.WindowTitle = Utf8ToWide(Config.GetString("Window", "Title", "Kurisu Engine"));
	Settings.Width = GetUInt("Window", "ResolutionSizeX", Settings.Width, true);
	Settings.Height = GetUInt("Window", "ResolutionSizeY", Settings.Height, true);
	Settings.bBorderless = Config.GetBool("Window", "Borderless", Settings.bBorderless);
	Settings.bVSync = Config.GetBool("Window", "VSync", Settings.bVSync);

	FSceneRenderOptions& Options = Settings.RenderOptions;
	Options.LightingModel = ParseLightingModel(Config.GetString("Rendering", "LightingModel", ""), Options.LightingModel);
	Options.LightCullingMode = ParseLightCullingMode(Config.GetString("Rendering", "LightCullingMode", ""), Options.LightCullingMode);
	Options.ShowFlags.AntiAliasing = Config.GetBool("Rendering", "EnableFXAA", Options.ShowFlags.AntiAliasing);
	Options.bGammaCorrection = Config.GetBool("Rendering", "GammaCorrection", Options.bGammaCorrection);
	Options.ShowFlags.Vignette = Config.GetBool("Rendering", "ShowVignette", Options.ShowFlags.Vignette);
	Options.ShowFlags.CameraOverlay = Config.GetBool("Rendering", "ShowCameraOverlay", Options.ShowFlags.CameraOverlay);
	Options.ShowFlags.SkeletalMeshes = Config.GetBool("Rendering", "ShowSkeletalMesh", Options.ShowFlags.SkeletalMeshes);
	Options.ShowFlags.Particles = Config.GetBool("Rendering", "ShowParticles", Options.ShowFlags.Particles);
	// [ShowFlags] 섹션은 플래그 이름 그대로 쓴다 (예: DepthOfField=0). 위의 예전 [Rendering] 키보다 우선한다.
	for (const FShowFlagInfo& Info : FEngineShowFlags::GetAll())
		if (Info.Category != EShowFlagCategory::Hidden)
			Options.ShowFlags.Set(Info, Config.GetBool("ShowFlags", Info.Name, Options.ShowFlags.Get(Info)));
	if (const FString Gamma = Config.GetString("Rendering", "DisplayGamma", ""); !Gamma.empty())
	{
		try
		{
			Options.DisplayGamma = FMath::Clamp(std::stof(Gamma), 1.0f, 3.0f);
		}
		catch (...)
		{
		}
	}

	Options.bCacheShadows = Config.GetBool("Rendering", "CacheShadows", Options.bCacheShadows);

	const int32 PcfMode = Config.GetInt("Rendering", "PcfMode", static_cast<int32>(Options.PcfMode));
	if (PcfMode >= 0 && PcfMode <= static_cast<int32>(EPcfMode::PCSS))
		Options.PcfMode = static_cast<EPcfMode>(PcfMode);

	Options.DirectionalShadowMapSize = GetUInt("Rendering", "DirectionalShadowMapSize", Options.DirectionalShadowMapSize, false);
	Options.PointShadowMapSize = GetUInt("Rendering", "PointShadowMapSize", Options.PointShadowMapSize, false);
	Options.SpotShadowMapSize = GetUInt("Rendering", "SpotShadowMapSize", Options.SpotShadowMapSize, false);

	// 플레이어가 설정 화면에서 고른 값이 있으면 창과 소리 설정을 그걸로 바꾼다.
	if (FGameUserSettings User; FGameUserSettings::Load(User))
	{
		Settings.bBorderless = User.bFullscreen;
		Settings.Width = User.bFullscreen ? 0 : User.Width; // 0은 주 모니터 해상도
		Settings.Height = User.bFullscreen ? 0 : User.Height;
		Settings.MasterVolume = User.MasterVolume;
	}
	return Settings;
}

bool FGameUserSettings::Load(FGameUserSettings& Out)
{
	FConfigFile Config;
	if (!Config.Load(Path))
		return false;
	const int32 W = Config.GetInt("Window", "ResolutionSizeX", static_cast<int32>(Out.Width));
	const int32 H = Config.GetInt("Window", "ResolutionSizeY", static_cast<int32>(Out.Height));
	if (W > 0 && H > 0)
	{
		Out.Width = static_cast<uint32>(W);
		Out.Height = static_cast<uint32>(H);
	}
	Out.bFullscreen = Config.GetBool("Window", "Fullscreen", Out.bFullscreen);
	Out.MasterVolume = FMath::Clamp(Config.GetInt("Audio", "MasterVolume", static_cast<int32>(Out.MasterVolume * 100.0f + 0.5f)), 0, 100) / 100.0f;
	return true;
}

void FGameUserSettings::Save() const
{
	std::error_code Ec;
	std::filesystem::create_directories(std::filesystem::path(Path).parent_path(), Ec);
	std::ofstream File(Path, std::ios::trunc);
	if (!File)
	{
		KRS_LOG(Warning, "Cannot save user settings: {}", Path);
		return;
	}
	File << "; 게임 설정 화면에서 저장한 값. DefaultGame.ini보다 우선한다.\n"
	     << "[Window]\n"
	     << "ResolutionSizeX=" << Width << "\n"
	     << "ResolutionSizeY=" << Height << "\n"
	     << "Fullscreen=" << (bFullscreen ? 1 : 0) << "\n"
	     << "[Audio]\n"
	     << "MasterVolume=" << static_cast<int32>(MasterVolume * 100.0f + 0.5f) << "\n";
}
