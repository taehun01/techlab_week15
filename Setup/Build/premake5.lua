local ProjectRoot = path.getabsolute("../..", _SCRIPT_DIR)

-- Build events run in Build/Projects. Keep their paths relative: cmd.exe
-- misreads the line after one that holds a non-ASCII (e.g. Korean) path,
-- which breaks multi-line build events when the engine lives in such a folder.
local function ProjectRelative(Path)
	local Prefix = ProjectRoot .. "/"
	if Path:sub(1, #Prefix):lower() ~= Prefix:lower() then
		error("Build event path is outside the engine folder: " .. Path)
	end
	return path.translate("../../" .. Path:sub(#Prefix + 1), "\\")
end

-- ImGui는 다른 외부 라이브러리처럼 소스에 포함한다.
if _ACTION and not os.isfile(ProjectRoot .. "/Source/ThirdParty/ImGui/imgui.h") then
	error("Bundled ImGui sources are missing. Restore Source/ThirdParty/ImGui from this repository.")
end

workspace "Kurisu"
	location (ProjectRoot)
	architecture "x64"
	startproject "KurisuEditor"

	configurations
	{
		"Debug",
		"Release",
	}


	multiprocessorcompile "On"

	-- 엔진 Debug lib·pdb가 수백 MB라 64비트 호스트 툴체인(컴파일러·링커)을 쓴다
	preferredtoolarchitecture "x86_64"

outputdir = "%{cfg.buildcfg}-%{cfg.system}-%{cfg.architecture}"

-- 엔진을 참조하는 exe는 KurisuEngine.lib 대신 엔진의 .obj를 직접 링크한다 (VS "라이브러리 종속성 입력 사용").
-- .obj를 직접 넘기면 링커가 하나도 버리지 않으므로 /WHOLEARCHIVE 없이도 UClass 정적 등록이 남는다.
-- /WHOLEARCHIVE + 증분 링크 조합은 바뀐 obj를 다시 링크할 때 간헐적으로 LNK1236(COFF 섹션 손상)이 나고
-- 다시 빌드하면 성공하는 MSVC 링커 문제가 있어 피한다.
local vstudio = require("vstudio")
premake.override(vstudio.vc2010.elements, "projectReferences", function(base, prj, ref)
	local calls = base(prj, ref)
	if prj.kind ~= "StaticLib" and ref.name == "KurisuEngine" then
		table.insert(calls, function()
			vstudio.vc2010.element("UseLibraryDependencyInputs", nil, "true")
		end)
	end
	return calls
end)

-- 에디터 FBX 임포터는 저장소에 포함한 Windows x64 동적 링크 SDK를 사용한다.
local FbxSdkRoot = path.join(ProjectRoot, "Source/ThirdParty/FBX")
if _ACTION then
	for _, File in ipairs({ "include/fbxsdk.h", "lib/x64/debug/libfbxsdk.lib", "lib/x64/debug/libfbxsdk.dll", "lib/x64/release/libfbxsdk.lib", "lib/x64/release/libfbxsdk.dll" }) do
		if not os.isfile(path.join(FbxSdkRoot, File)) then
			error("Bundled FBX SDK file is missing: " .. File)
		end
	end
end

IncludeDir = {}
IncludeDir["ImGui"] = ProjectRoot .. "/Source/ThirdParty/ImGui"
IncludeDir["ImGuiNodeEditor"] = ProjectRoot .. "/Source/ThirdParty/ImGuiNodeEditor"
IncludeDir["stb"]   = ProjectRoot .. "/Source/ThirdParty/stb"
IncludeDir["json"]  = ProjectRoot .. "/Source/ThirdParty/json"
IncludeDir["DDSLoader"] = ProjectRoot .. "/Source/ThirdParty/DDSLoader"
IncludeDir["lua"]   = ProjectRoot .. "/Source/ThirdParty/lua/src"
IncludeDir["sol2"]  = ProjectRoot .. "/Source/ThirdParty/sol2/include"
IncludeDir["miniaudio"]  = ProjectRoot .. "/Source/ThirdParty/miniaudio"
IncludeDir["TetGen"] = ProjectRoot .. "/Source/ThirdParty/TetGen"

-- CPU-only PhysX 4.1.2 (the study guide's 4.1 branch). Core/Cooking are DLLs.
local PhysXSdkRoot = path.join(ProjectRoot, "Source/ThirdParty/PhysX")
local PhysXLibraries = {
	"PhysX_64", "PhysXCommon_64", "PhysXFoundation_64", "PhysXCooking_64",
	"PhysXExtensions_static_64", "PhysXPvdSDK_static_64",
	"PhysXCharacterKinematic_static_64", "PhysXVehicle_static_64",
}
local PhysXDlls = { "PhysX_64", "PhysXCommon_64", "PhysXFoundation_64", "PhysXCooking_64" }
if _ACTION then
	if not os.isfile(path.join(PhysXSdkRoot, "include/PxPhysicsAPI.h")) then
		error("Bundled PhysX SDK is missing. Restore Source/ThirdParty/PhysX or run Setup/Build/InstallPhysX.ps1.")
	end
	for _, Config in ipairs({ "debug", "release" }) do
		for _, Library in ipairs(PhysXLibraries) do
			if not os.isfile(path.join(PhysXSdkRoot, "lib/x64", Config, Library .. ".lib")) then
				error("Bundled PhysX library is missing: " .. Config .. "/" .. Library)
			end
		end
		for _, Dll in ipairs(PhysXDlls) do
			if not os.isfile(path.join(PhysXSdkRoot, "lib/x64", Config, Dll .. ".dll")) then
				error("Bundled PhysX DLL is missing: " .. Config .. "/" .. Dll)
			end
		end
	end
end

local function ConfigurePhysX(IsExecutable)
	externalincludedirs { path.join(PhysXSdkRoot, "include") }
	if not IsExecutable then return end
	-- SDK PDBs are not bundled; suppress missing-symbol warnings at the EXE link step.
	linkoptions { "/IGNORE:4099" }
	-- Import/helper libraries belong on the final EXEs, like the D3D libraries.
	for _, Library in ipairs(PhysXLibraries) do links { Library .. ".lib" } end
	for _, Config in ipairs({ "Debug", "Release" }) do
		local SdkConfig = (Config == "Debug") and "debug" or "release"
		local SdkLibDir = path.join(PhysXSdkRoot, "lib/x64", SdkConfig)
		filter ("configurations:" .. Config)
			libdirs { SdkLibDir }
			for _, Dll in ipairs(PhysXDlls) do
				postbuildcommands { '{COPYFILE} "' .. ProjectRelative(path.join(SdkLibDir, Dll .. ".dll")) .. '" "%{cfg.targetdir}"' }
			end
	end
	filter {}
end

local NvClothSdkRoot = path.join(ProjectRoot, "Source/ThirdParty/NvCloth")
local NvClothBuilds = {
	{ Config = "Debug", Folder = "debug", Name = "NvClothDEBUG_x64" },
	{ Config = "Release", Folder = "release", Name = "NvCloth_x64" },
}

local function ConfigureNvCloth(IsExecutable)
	if not IsExecutable then
		-- NvCloth uses the PxShared headers from its own SDK. Search those
		-- before the project's external PhysX headers in the cloth sources.
		filter "files:**Physics/Cloth/**.cpp"
			enablepch "Off"
			buildoptions {
				'/I"' .. ProjectRelative(path.join(NvClothSdkRoot, "include")) .. '"',
				'/I"' .. ProjectRelative(path.join(NvClothSdkRoot, "pxshared")) .. '"',
			}
		filter {}
		return
	end

	for _, Build in ipairs(NvClothBuilds) do
		local SdkLibDir = path.join(NvClothSdkRoot, "lib/x64", Build.Folder)
		local Dll = path.join(SdkLibDir, Build.Name .. ".dll")
		filter ("configurations:" .. Build.Config)
			libdirs { SdkLibDir }
			links { Build.Name .. ".lib" }
			postbuildcommands { '{COPYFILE} "' .. ProjectRelative(Dll) .. '" "%{cfg.targetdir}"' }
	end
	filter {}
end

-- premake의 filter는 project()를 만나면 초기화된다.
-- 두 프로젝트가 같은 런타임(/MDd vs /MD)으로 컴파일되지 않으면 링크가 실패하므로
-- 공통 설정을 함수로 묶어 각 프로젝트에서 호출한다.
function CommonSettings()
	language   "C++"
	cppdialect "C++20"
	staticruntime "off"
	characterset  "Unicode"

	targetdir (ProjectRoot .. "/Build/Bin/" .. outputdir)
	objdir    (ProjectRoot .. "/Build/Intermediate/" .. outputdir .. "/%{prj.name}")
	-- 에셋·쉐이더를 상대 경로로 읽으므로 작업 디렉터리는 저장소 루트다.
	debugdir (ProjectRoot)

	defines
	{
		"WIN32_LEAN_AND_MEAN",
		"NOMINMAX",
		"UNICODE",
		"_UNICODE",
		"SOL_ALL_SAFETIES_ON=1", 
	}

	filter "files:**.hlsl"
		excludefrombuild "On"

	filter "system:windows"
		systemversion "latest"
		buildoptions { "/utf-8" }
		defines { "ENGINE_PLATFORM_WINDOWS" }

	filter "configurations:Debug"
		defines { "ENGINE_DEBUG", "_DEBUG" }
		runtime  "Debug"
		symbols  "on"

	filter "configurations:Release"
		defines  { "ENGINE_RELEASE", "NDEBUG" }
		runtime  "Release"
		optimize "on"
		symbols  "on"


	filter {}
end

-- 헤더 툴 (UE의 UnrealHeaderTool 역할). 엔진 코드에 의존하지 않고 std만 쓴다.
-- KurisuEngine / KurisuEditor가 빌드 전에 이 exe로 *.generated.h를 만든다.
HeaderTool = '"' .. ProjectRelative(ProjectRoot .. '/Build/Bin/' .. outputdir .. '/KurisuHeaderTool.exe') .. '"'
GeneratedDir = ProjectRelative(ProjectRoot .. "/Build/Generated")

-- 게임 모듈 (UE의 게임 모듈). 게임 전용 클래스(캐릭터, 컨트롤러, GameMode 등)를 엔진과 나눠 둔다.
-- 엔진(KurisuEngine)은 이 모듈을 모르고, 에디터와 게임 실행 파일이 각각 이 소스를 함께 컴파일한다
-- (UE가 게임 모듈을 에디터·게임 타깃에 링크하는 것과 같다). 정적 라이브러리로 두면 참조되지 않는
-- UCLASS의 .obj를 링커가 버려 클래스 등록이 빠지므로 실행 파일에 직접 넣는다.
function AddGameplayModule()
	files
	{
		ProjectRoot .. "/Source/Gameplay/**.h",
		ProjectRoot .. "/Source/Gameplay/**.cpp",
	}
	includedirs { ProjectRoot .. "/Build/Generated/Gameplay" }
	prebuildcommands { HeaderTool .. ' Gameplay "' .. GeneratedDir .. '\\Gameplay" "' .. ProjectRelative(ProjectRoot .. '/Source/Gameplay') .. '"' }
end

project "KurisuHeaderTool"
	location (ProjectRoot .. "/Build/Projects")
	kind     "ConsoleApp"
	CommonSettings()

	files
	{
		ProjectRoot .. "/Source/Programs/KurisuHeaderTool/**.h",
		ProjectRoot .. "/Source/Programs/KurisuHeaderTool/**.cpp",
	}

-- 런타임. 에디터를 모른다. include 경로에 Source/Editor가 없는 것이 그 방벽이다.
project "KurisuEngine"
	location (ProjectRoot .. "/Build/Projects")
	kind     "StaticLib"
	CommonSettings()
	ConfigurePhysX(false)
	ConfigureNvCloth(false)

	pchheader "EnginePCH.h"
	pchsource (ProjectRoot .. "/Source/Runtime/EnginePCH.cpp")
	
	-- Recast/Detour 포함 코드
	local nav = ProjectRoot .. "/Source/ThirdParty/RecastNavigation"

	includedirs { nav .. "/Recast/Include", nav .. "/Detour/Include" }
	files {
	    nav .. "/Recast/Include/*.h", nav .. "/Recast/Source/*.cpp",
	    nav .. "/Detour/Include/*.h", nav .. "/Detour/Source/*.cpp",
	}
	vpaths { ["ThirdParty/RecastNavigation/*"] = nav .. "/**" }
	
	filter "files:**/RecastNavigation/**.cpp"
	    enablepch "Off"
	filter {}
	
	files
	{
		ProjectRoot .. "/Source/Runtime/**.h",
		ProjectRoot .. "/Source/Runtime/**.hpp",
		ProjectRoot .. "/Source/Runtime/**.cpp",
		"%{IncludeDir.DDSLoader}/*.h",
		"%{IncludeDir.DDSLoader}/*.cpp",
		"%{IncludeDir.TetGen}/tetgen.h",
		"%{IncludeDir.TetGen}/tetgen.cxx",
		"%{IncludeDir.TetGen}/predicates.cxx",
	}

	includedirs
	{
		ProjectRoot .. "/Source/Runtime",
		ProjectRoot .. "/Build/Generated/Runtime",   -- 추가
		"%{IncludeDir.stb}",
		"%{IncludeDir.json}",
		"%{IncludeDir.DDSLoader}",
		"%{IncludeDir.miniaudio}",
		"%{IncludeDir.lua}",
		"%{IncludeDir.sol2}",
		"%{IncludeDir.TetGen}",
	}

	-- Lua는 엔진에 포함한다. 인터프리터/컴파일러 실행 파일의 main은 제외한다.
	files { "%{IncludeDir.lua}/*.h", "%{IncludeDir.lua}/*.c" }
	removefiles { "%{IncludeDir.lua}/lua.c", "%{IncludeDir.lua}/luac.c" }
	-- Once vpaths is used, map every source tree explicitly. Unmapped files
	-- can inherit the temporary drive root as a virtual folder during generation.
	vpaths
	{
		["Runtime/*"] = ProjectRoot .. "/Source/Runtime/**",
		["ThirdParty/DDSLoader/*"] = "%{IncludeDir.DDSLoader}/**",
		["ThirdParty/Lua/*"] = "%{IncludeDir.lua}/*",
		["ThirdParty/TetGen/*"] = "%{IncludeDir.TetGen}/*",
	}
	filter "files:**/TetGen/**.cxx"
		enablepch "Off"
		defines { "TETLIBRARY", "_CRT_SECURE_NO_WARNINGS" }
		warnings "Off"
	filter {}
	filter "files:**/lua/src/**.c"
		compileas "C"
		enablepch "Off"
	filter {}

	dependson { "KurisuHeaderTool" }
	prebuildcommands { HeaderTool .. ' Runtime "' .. GeneratedDir .. '\\Runtime" "' .. ProjectRelative(ProjectRoot .. '/Source/Runtime') .. '"' }

	-- sol2 템플릿이 섹션 수 제한을 넘긴다
	filter "files:**/Script/**.cpp"
		buildoptions { "/bigobj" }
	filter {}

	-- d3d11·dxgi 등 시스템 라이브러리는 여기서 링크하지 않는다. exe 프로젝트들이 링크한다.
	-- 정적 라이브러리가 임포트 라이브러리를 품고 있으면 exe가 엔진 산출물을 통째로 링크할 때 그것까지 끌어와
	-- __NULL_IMPORT_DESCRIPTOR 중복 정의(LNK2005)가 난다.

	filter "files:**/DDSLoader/**.cpp"
		enablepch "Off"
	filter {}

	filter "files:**/Audio/MiniaudioImpl.cpp"
		enablepch "Off"
	filter {}

-- 에디터 애플리케이션. 정적 메시와 스켈레탈 메시 뷰어는 에디터 내부에서 실행한다.
project "KurisuEditor"
	location (ProjectRoot .. "/Build/Projects")
	kind     "WindowedApp"
	CommonSettings()
	ConfigurePhysX(true)
	ConfigureNvCloth(true)

	-- FBX 해석은 Editor에서 수행하고 Runtime/Game은 SDK에 의존하지 않는다.
	includedirs { path.join(FbxSdkRoot, "include"), ProjectRoot, ProjectRoot .. "/Source/Editor/Resources" }
	defines { "FBXSDK_SHARED" }
	links { "libfbxsdk.lib" }

	for _, Config in ipairs({ "Debug", "Release" }) do
		local SdkConfig = (Config == "Debug") and "debug" or "release"
		local SdkLibDir = path.join(FbxSdkRoot, "lib/x64", SdkConfig)
		filter ("configurations:" .. Config)
			libdirs { SdkLibDir }
			postbuildcommands { '{COPYFILE} "' .. ProjectRelative(path.join(SdkLibDir, "libfbxsdk.dll")) .. '" "%{cfg.targetdir}"' }
	end
	filter {}

	pchheader "EnginePCH.h"
	pchsource (ProjectRoot .. "/Source/Editor/EditorPCH.cpp")

	links { "KurisuEngine" }

	-- ImGui와 NodeEditor는 에디터에서만 컴파일하고 엔진 PCH를 사용하지 않는다.
	files
	{
		"%{IncludeDir.ImGui}/*.h",
		"%{IncludeDir.ImGui}/*.cpp",
		"%{IncludeDir.ImGui}/backends/imgui_impl_win32.*",
		"%{IncludeDir.ImGui}/backends/imgui_impl_dx11.*",
		"%{IncludeDir.ImGuiNodeEditor}/*.h",
		"%{IncludeDir.ImGuiNodeEditor}/*.cpp",
		"%{IncludeDir.ImGuiNodeEditor}/*.inl",
	}
	vpaths
	{
		["Editor/*"] = ProjectRoot .. "/Source/Editor/**",
		["Gameplay/*"] = ProjectRoot .. "/Source/Gameplay/**",
		["Runtime/*"] = ProjectRoot .. "/Source/Runtime/**",
		["ThirdParty/ImGui/*"] = "%{IncludeDir.ImGui}/**",
		["ThirdParty/ImGuiNodeEditor/*"] = "%{IncludeDir.ImGuiNodeEditor}/**",
	}
	filter "files:**/ThirdParty/**.cpp"
		enablepch "Off"
	filter {}

	-- UClass는 헤더의 정적 객체가 등록하므로, exe가 직접 참조하지 않는 클래스의 .obj를 링커가 버리면
	-- 그 클래스가 등록되지 않아 씬 로드 때 액터가 사라진다. 엔진 .obj를 lib가 아닌 obj로 전부 링크해 막는다
	-- (위 projectReferences 재정의의 UseLibraryDependencyInputs).

	files
	{
		ProjectRoot .. "/Source/Editor/**.h",
		ProjectRoot .. "/Source/Editor/**.cpp",
		ProjectRoot .. "/Source/Editor/**.rc",   -- 창·exe 아이콘
		-- 프로세스 ANSI 코드 페이지를 UTF-8로 둔다. 한글 프로젝트 경로가 char 경로 API에서 깨지지 않게 한다.
		ProjectRoot .. "/Source/Runtime/Launch/KurisuApp.manifest",
	}


	-- Release builds package KurisuGame.exe into the editor distribution, so the
	-- game must finish first. Solution dependencies cannot be per-configuration,
	-- so Debug editor builds also build the (small) game launcher.
	dependson { "KurisuHeaderTool", "KurisuGame" }
	prebuildcommands { HeaderTool .. ' Editor "' .. GeneratedDir .. '\\Editor" "' .. ProjectRelative(ProjectRoot .. '/Source/Editor') .. '"' }
	AddGameplayModule()

	includedirs
	{
		ProjectRoot .. "/Source",             -- "Editor/OutputLog/ConsolePanel.h"처럼 Source 기준 include를 쓴다
		ProjectRoot .. "/Source/Runtime",
		ProjectRoot .. "/Source/Programs",
		ProjectRoot .. "/Build/Generated/Runtime",   -- 추가: 엔진 헤더가 include하는 generated.h
		ProjectRoot .. "/Build/Generated/Editor",    -- 추가
		"%{IncludeDir.ImGui}",
		"%{IncludeDir.ImGui}/backends",
		"%{IncludeDir.ImGuiNodeEditor}",
		"%{IncludeDir.stb}",
		"%{IncludeDir.json}",
		"%{IncludeDir.lua}",
		"%{IncludeDir.sol2}",
	}

	links
	{
		"d3d11.lib",
		"dxgi.lib",
		"dxguid.lib",
		"d3dcompiler.lib",
	}



	filter {}

-- Release editor builds also produce a source-free portable distribution.
filter "configurations:Release"
	postbuildcommands {
		'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "' .. ProjectRelative(ProjectRoot .. "/Setup/Packaging/PackageEditor.ps1") .. '" -Configuration Release -VCToolsInstallDir "$(VCToolsInstallDir)."'
	}
filter {}

-- Game launcher settings. Release editor distributions reuse this executable.
function ConfigureGameRuntime()
	location (ProjectRoot .. "/Build/Projects")
	kind     "WindowedApp"
	CommonSettings()
	ConfigurePhysX(true)
	ConfigureNvCloth(true)

	pchheader "EnginePCH.h"
	pchsource (ProjectRoot .. "/Source/Game/GamePCH.cpp")

	links { "KurisuEngine" }

	-- 에디터와 같은 이유로 엔진 .obj를 직접 링크한다. 게임 코드는 라이트 액터 등을 직접 참조하지 않아 특히 빠지기 쉽다.

	files
	{
		ProjectRoot .. "/Source/Game/**.h",
		ProjectRoot .. "/Source/Game/**.cpp",
		ProjectRoot .. "/Source/Game/**.rc",   -- 아이콘을 넣을 때
		ProjectRoot .. "/Source/Runtime/Launch/KurisuApp.manifest",   -- 에디터와 같은 이유 (UTF-8 코드 페이지)
	}
	dependson { "KurisuHeaderTool" }
	AddGameplayModule()

	includedirs
	{
		ProjectRoot .. "/Source",
		ProjectRoot .. "/Source/Runtime",
		ProjectRoot .. "/Build/Generated/Runtime",
		"%{IncludeDir.stb}",
		"%{IncludeDir.json}",
		"%{IncludeDir.lua}",
		"%{IncludeDir.sol2}",
	}

	links
	{
		"d3d11.lib",
		"dxgi.lib",
		"dxguid.lib",
		"d3dcompiler.lib",
	}
end

-- The launcher is built from engine sources plus the Gameplay module.
-- Game packaging and the editor distribution both copy this one executable.
project "KurisuGame"
	ConfigureGameRuntime()
	targetname "KurisuGame"
	targetdir (ProjectRoot .. "/Build/Bin/" .. outputdir)
	objdir (ProjectRoot .. "/Build/Intermediate/" .. outputdir .. "/KurisuGame")
	debugdir (ProjectRoot .. "/DefaultProject")
	debugargs { "DefaultProject.kproject" }

-- 셰이더를 VS에서 편집하기 위한 보기 전용 프로젝트 (언리얼의 Shaders와 같은 역할).
-- 에셋(Assets)은 에디터 Content Drawer에서 다루므로 솔루션에 넣지 않는다.
-- 새 셰이더 파일은 SlnGenerator.bat을 다시 돌려야 목록에 반영된다.
project "Shaders"
	location (ProjectRoot .. "/Build/Projects")
	kind     "Utility"

	files { ProjectRoot .. "/EngineResources/Shaders/**.hlsl" }
	files { ProjectRoot .. "/EngineResources/Shaders/**.hlsli" }
	-- VS의 논리 필터만 분류한다. 런타임에서 사용하는 실제 파일 경로는 유지한다.
	local ShaderRoot = ProjectRoot .. "/EngineResources/Shaders/"
	local ShaderGroups =
	{
		Common = { "*.hlsli" },
		Surface = { "DefaultShader.hlsl", "UberLit.hlsl", "StaticMeshTranslucentShader.hlsl", "DecalShader.hlsl", "SkyboxShader.hlsl" },
		Depth = { "DepthPrepass.hlsl", "SceneDepthShader.hlsl" },
		Shadows = { "Shadow*.hlsl", "CascadeFloorShader.hlsl" },
		Lighting = { "TileBasedLightCulling.hlsl", "LightCullingDebug.hlsl" },
		PostProcess = { "CameraOverlay.hlsl", "FxaaShader.hlsl", "HeightFogShader.hlsl", "OutlineShader.hlsl", "ToneMapShader.hlsl", "RewindVhs.hlsl" },
		Effects = { "BillboardShader.hlsl" },
		Editor = { "BoundingBoxShader.hlsl", "GizmoShader.hlsl", "GridShader*.hlsl" },
		UI = { "TextShader.hlsl", "UIShader.hlsl" },
	}
	local ShaderFilters = {}
	local ClassifiedShaders = {}
	for Group, Patterns in pairs(ShaderGroups) do
		local Paths = {}
		for _, Pattern in ipairs(Patterns) do
			for _, File in ipairs(os.matchfiles(ShaderRoot .. Pattern)) do
				table.insert(Paths, File)
				ClassifiedShaders[File] = true
			end
		end
		ShaderFilters[Group .. "/*"] = Paths
	end
	-- 겹치는 와일드카드 대신 미분류 파일만 따로 매핑해 필터 우선순위에 의존하지 않는다.
	local Uncategorized = {}
	for _, Pattern in ipairs({ "**.hlsl", "**.hlsli" }) do
		for _, File in ipairs(os.matchfiles(ShaderRoot .. Pattern)) do
			if not ClassifiedShaders[File] then
				table.insert(Uncategorized, File)
			end
		end
	end
	ShaderFilters["Uncategorized/*"] = Uncategorized
	vpaths (ShaderFilters)

	filter "files:**.hlsl"
		excludefrombuild "On"

	filter "files:**.hlsli"
		excludefrombuild "On"

	filter {}


