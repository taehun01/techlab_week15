$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$engineLib = Join-Path $repoRoot 'Build/Bin/Debug-windows-x86_64/KurisuEngine.lib'
if (!(Test-Path -LiteralPath $engineLib)) { throw 'Build KurisuEngine Debug x64 before running these tests.' }

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$installation = $null
if (Test-Path -LiteralPath $vswhere) {
    $installation = & $vswhere -latest -prerelease -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
        Select-Object -First 1
}
$vcvars = $null
if ($installation) {
    $vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
} else {
    $vcvars = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio' -Recurse -Filter 'vcvars64.bat' -ErrorAction SilentlyContinue |
        Select-Object -ExpandProperty FullName -First 1
}
if (!$vcvars -or !(Test-Path -LiteralPath $vcvars)) { throw 'MSVC x64 tools were not found.' }

$outputDir = Join-Path $repoRoot 'Build/PhotoGameplayStateTests'
$testScript = Join-Path $outputDir 'BuildTests.cmd'
New-Item -ItemType Directory -Path $outputDir -Force | Out-Null

$includes = @(
    "$repoRoot\Source",
    "$repoRoot\Source\Runtime",
    "$repoRoot\Build\Generated\Runtime",
    "$repoRoot\Build\Generated\Gameplay",
    "$repoRoot\Source\ThirdParty\json",
    "$repoRoot\Source\ThirdParty\stb",
    "$repoRoot\Source\ThirdParty\lua\src",
    "$repoRoot\Source\ThirdParty\sol2\include",
    "$repoRoot\Source\ThirdParty\PhysX\include",
    "$repoRoot\Source\ThirdParty\NvCloth\include",
    "$repoRoot\Source\ThirdParty\FBX\include"
)

$libDirs = @(
    "$repoRoot\Source\ThirdParty\PhysX\lib\x64\debug",
    "$repoRoot\Source\ThirdParty\NvCloth\lib\x64\debug",
    "$repoRoot\Source\ThirdParty\FBX\lib\x64\debug"
)

$libs = @(
    "`"$engineLib`"",
    'PhysX_64.lib', 'PhysXCommon_64.lib', 'PhysXFoundation_64.lib', 'PhysXCooking_64.lib',
    'PhysXExtensions_static_64.lib', 'PhysXPvdSDK_static_64.lib', 'PhysXCharacterKinematic_static_64.lib',
    'PhysXVehicle_static_64.lib', 'NvClothDEBUG_x64.lib', 'libfbxsdk.lib',
    'd3d11.lib', 'dxgi.lib', 'dxguid.lib', 'd3dcompiler.lib', 'windowscodecs.lib', 'ole32.lib', 'user32.lib', 'shell32.lib'
)

$compile = 'cl /nologo /EHsc /MDd /Z7 /std:c++20 /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DENGINE_PLATFORM_WINDOWS /DENGINE_DEBUG /DFBXSDK_SHARED'
$compile += ' ' + (($includes | ForEach-Object { '/I "' + $_ + '"' }) -join ' ')
$compile += ' "' + $PSScriptRoot + '\PhotoGameplayStateTests.cpp"'
$compile += ' "' + $repoRoot + '\Source\Gameplay\PhotoPuzzle\PhotoGameplayState.cpp"'
$compile += ' "' + $repoRoot + '\Source\Gameplay\PhotoPuzzle\PhotoPlacementSafety.cpp"'
$compile += ' "' + $repoRoot + '\Source\Gameplay\PhotoPuzzle\PhotoAsset.cpp"'
$compile += ' "' + $repoRoot + '\Source\Gameplay\PhotoPuzzle\PhotoProtection.cpp"'
$compile += ' "' + $repoRoot + '\Source\Gameplay\PhotoPuzzle\PhotoCuttableComponent.cpp"'
$compile += ' /link ' + (($libDirs | ForEach-Object { '/LIBPATH:"' + $_ + '"' }) -join ' ')
$compile += ' ' + ($libs -join ' ')
$compile += ' /OUT:PhotoGameplayStateTests.exe'

$binDir = Join-Path $repoRoot 'Build/Bin/Debug-windows-x86_64'
$runtimeDllDirs = (@($binDir) + $libDirs) -join ';'
$headerTool = Join-Path $binDir 'KurisuHeaderTool.exe'
if (Test-Path -LiteralPath $headerTool) {
    & $headerTool Gameplay (Join-Path $repoRoot 'Build/Generated/Gameplay') (Join-Path $repoRoot 'Source/Gameplay')
    if ($LASTEXITCODE -ne 0) { throw 'KurisuHeaderTool Gameplay failed.' }
}
[IO.File]::WriteAllLines($testScript, @(
    '@echo off',
    ('call "' + $vcvars + '" >nul'),
    'if errorlevel 1 exit /b %errorlevel%',
    ('set "PATH=' + $runtimeDllDirs + ';%PATH%"'),
    ('cd /d "' + $outputDir + '"'),
    $compile,
    'if errorlevel 1 exit /b %errorlevel%',
    'PhotoGameplayStateTests.exe'
))

& $testScript
if ($LASTEXITCODE -ne 0) { throw 'PhotoGameplayState tests failed.' }
Write-Host 'PhotoGameplayState tests passed.'
