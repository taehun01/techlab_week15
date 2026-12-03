#Requires -Version 7.0
param([string]$LuaPath='out/GarenDemoLuaCheck/lua.exe')
$ErrorActionPreference='Stop'
$laneRepo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$laneOutput=Join-Path $laneRepo 'out/GarenLaneNavigationCheck'
New-Item -ItemType Directory -Force -Path $laneOutput | Out-Null
$laneScene=Get-Content (Join-Path $laneRepo 'MyProject/Content/Scenes/GarenDemo.scene') -Raw | ConvertFrom-Json
$laneTile=Join-Path $laneOutput 'RiftNav.bin'
[IO.File]::WriteAllBytes($laneTile,[Convert]::FromHexString($laneScene.NavigationData.Agents[0].Tile))
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$laneVS=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$laneCompiler=Join-Path $laneVS 'VC/Auxiliary/Build/vcvars64.bat'
$laneArguments=@('/nologo','/EHsc','/std:c++17','/O2',('/I"'+$laneRepo+'/Source/ThirdParty/RecastNavigation/Detour/Include"'),('/Fe:"'+$laneOutput+'/LaneNavigation.exe"'),('/Fo"'+$laneOutput+'/"'),('"'+$PSScriptRoot+'/GarenDemoLaneNavigation.cpp"'))
$laneArguments+=@(Get-ChildItem (Join-Path $laneRepo 'Source/ThirdParty/RecastNavigation/Detour/Source/*.cpp') | ForEach-Object {'"'+$_.FullName+'"'})
$laneResponse=Join-Path $laneOutput 'build.rsp'
[IO.File]::WriteAllLines($laneResponse,$laneArguments)
$laneBatch=Join-Path $laneOutput 'build.cmd'
[IO.File]::WriteAllLines($laneBatch,@('@echo off',('call "'+$laneCompiler+'" >nul'),('cl @"'+$laneResponse+'"')))
& $laneBatch
if($LASTEXITCODE -ne 0){throw 'Navigation check compilation failed'}
Push-Location $laneRepo
try {
    $laneFixtures=Join-Path $laneOutput 'Paths.txt'
    & $LuaPath (Join-Path $PSScriptRoot 'ExportGarenLanePaths.lua') $laneFixtures
    if($LASTEXITCODE -ne 0){throw 'Lane fixture export failed'}
    & (Join-Path $laneOutput 'LaneNavigation.exe') $laneTile $laneFixtures
    if($LASTEXITCODE -ne 0){throw 'Actual baked lane path validation failed'}
} finally {Pop-Location}
