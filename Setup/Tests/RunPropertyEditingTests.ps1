# Requires an existing Debug editor build for unchanged engine/editor object files.
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$outputDir = Join-Path $repoRoot 'Build/PropertyEditingTests'
$linkLog = Join-Path $repoRoot 'Build/Intermediate/Debug-windows-x86_64/KurisuEditor/KurisuEditor.tlog/link.command.1.tlog'
if (!(Test-Path -LiteralPath $linkLog)) { throw 'Build KurisuEditor Debug x64 before running these tests.' }
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$installation) { throw 'MSVC x64 tools were not found.' }
$vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Path $outputDir -Force | Out-Null

$modules = @(
    'Source/Editor/Details/DetailsPanel.cpp',
    'Source/Editor/Details/DetailCustomization.cpp',
    'Source/Editor/KurisuEd/EditorEngine.cpp',
    'Source/Editor/Details/PropertyEditor.cpp',
    'Source/Editor/Details/AssetPropertyCustomizations.cpp',
    'Source/Editor/Details/PropertyGrid.cpp',
    'Source/Editor/Details/ComponentDetailCustomizations.cpp'
)
$tests = @('PropertyEditingWidgets', 'PropertyEditingTransactions')
$includes = @('.', 'Source', 'Source/Runtime', 'Source/Programs', 'Build/Generated/Runtime', 'Build/Generated/Editor',
    'Source/ThirdParty/RecastNavigation/Recast/Include', 'Source/ThirdParty/RecastNavigation/Detour/Include',
    'Source/ThirdParty/FBX/include', 'Source/ThirdParty/PhysX/include', 'Source/ThirdParty/NvCloth/include',
    'Source/ThirdParty/ImGui', 'Source/ThirdParty/ImGui/backends', 'Source/ThirdParty/ImGuiNodeEditor',
    'Source/ThirdParty/json', 'Source/ThirdParty/stb', 'Source/ThirdParty/lua/src', 'Source/ThirdParty/sol2/include')
$compile = 'cl /nologo /c /Z7 /Y- /EHsc /MDd /bigobj /std:c++20 /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /DSOL_ALL_SAFETIES_ON=1 /DENGINE_PLATFORM_WINDOWS /DENGINE_DEBUG /DFBXSDK_SHARED'
$compile += ' /Fo"' + $outputDir.Replace('\', '/') + '/" '
$compile += ($includes | ForEach-Object { '/I "' + $_ + '"' }) -join ' '
$compile += ' ' + (($modules + ($tests | ForEach-Object { 'Setup/Tests/' + $_ + '.cpp' })) -join ' ')
$commands = @('@echo off', ('call "' + $vcvars + '" >nul'), 'if errorlevel 1 exit /b %errorlevel%', $compile, 'if errorlevel 1 exit /b %errorlevel%')
$linkTemplate = (Get-Content -LiteralPath $linkLog -Encoding Unicode | Select-Object -Skip 1) -join "`r`n"
foreach ($test in $tests) {
    $arguments = $linkTemplate
    foreach ($module in $modules) {
        $name = [IO.Path]::GetFileNameWithoutExtension($module)
        $replacement = '"' + (Join-Path $outputDir ($name + '.obj')) + '"'
        $arguments = [regex]::Replace($arguments, '(?i)"[^"\r\n]*[\\/]' + [regex]::Escape($name) + '\.obj"', [System.Text.RegularExpressions.MatchEvaluator]{ param($match) $replacement })
    }
    foreach ($option in @('OUT', 'PDB', 'IMPLIB')) {
        $extension = @{ OUT = '.exe'; PDB = '.pdb'; IMPLIB = '.lib' }[$option]
        $replacement = '/' + $option + ':"' + (Join-Path $outputDir ($test + $extension)) + '"'
        $arguments = [regex]::Replace($arguments, '(?i)/' + $option + ':"[^"]+"', [System.Text.RegularExpressions.MatchEvaluator]{ param($match) $replacement })
    }
    $arguments = $arguments.Replace('/SUBSYSTEM:WINDOWS', '/SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup')
    $arguments += "`r`n/DEBUG:NONE /INCREMENTAL:NO `"" + (Join-Path $outputDir ($test + '.obj')) + "`"`r`n"
    $response = Join-Path $outputDir ($test + '.rsp')
    [IO.File]::WriteAllText($response, $arguments)
    $commands += 'link @"' + $response + '"'
    $commands += 'if errorlevel 1 exit /b %errorlevel%'
}
$commands += 'exit /b 0'
$buildScript = Join-Path $outputDir 'BuildTests.cmd'
[IO.File]::WriteAllLines($buildScript, $commands)
$previousPath = $env:PATH
Push-Location $repoRoot
try {
    & $env:ComSpec /d /c ('"' + $buildScript + '"')
    if ($LASTEXITCODE -ne 0) { throw 'Property editing test build failed.' }
    $env:PATH = (Join-Path $repoRoot 'Build/Bin/Debug-windows-x86_64') + ';' + $env:PATH
    foreach ($test in $tests) {
        & (Join-Path $outputDir ($test + '.exe'))
        if ($LASTEXITCODE -ne 0) { throw "$test failed." }
    }
} finally {
    $env:PATH = $previousPath
    Pop-Location
}
