$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$engineLib = Join-Path $repoRoot 'Build/Bin/Debug-windows-x86_64/KurisuEngine.lib'
if (!(Test-Path -LiteralPath $engineLib)) { throw 'Build KurisuEngine Debug x64 before running these tests.' }

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$installation = $null
if (Test-Path -LiteralPath $vswhere) {
    $installation = & $vswhere -latest -prerelease -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
$vcvars = $null
if ($installation) {
    $vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
} else {
    $vcvars = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio' -Recurse -Filter 'vcvars64.bat' -ErrorAction SilentlyContinue |
        Select-Object -ExpandProperty FullName -First 1
}
if (!$vcvars -or !(Test-Path -LiteralPath $vcvars)) { throw 'MSVC x64 tools were not found.' }
$outputDir = Join-Path $repoRoot 'Build/PerspectivePhotoTests'
$testScript = Join-Path $outputDir 'BuildTests.cmd'
New-Item -ItemType Directory -Path $outputDir -Force | Out-Null

$compile = 'cl /nologo /EHsc /MDd /Z7 /std:c++20 /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX'
$compile += ' /I "' + $repoRoot + '\Source" /I "' + $repoRoot + '\Source\Runtime" /I "' + $repoRoot + '\Source\ThirdParty\json"'
$compile += ' "' + $PSScriptRoot + '\PerspectivePhotoTests.cpp" "' + $repoRoot + '\Source\Gameplay\PhotoPuzzle\PerspectivePhotoMath.cpp"'
$compile += ' /link "' + $engineLib + '" /OUT:PerspectivePhotoTests.exe'
[IO.File]::WriteAllLines($testScript, @(
    '@echo off', ('call "' + $vcvars + '" >nul'), 'if errorlevel 1 exit /b %errorlevel%',
    ('cd /d "' + $outputDir + '"'), $compile, 'if errorlevel 1 exit /b %errorlevel%', 'PerspectivePhotoTests.exe'))

& $testScript
if ($LASTEXITCODE -ne 0) { throw 'Perspective photo tests failed.' }
Write-Host 'Perspective photo tests passed.'
