#requires -Version 5.1
$ErrorActionPreference = 'Stop'
$engineRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$solution = Join-Path $engineRoot 'Kurisu.slnx'
$aliasCreated = $false

# Rewrite temporary paths while preserving unchanged files and their UTF-8 BOM.
function Update-GeneratedFile([string]$Path, [string[]]$From, [string[]]$To) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    $hasBom = $bytes.Length -ge 3 -and
        $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF
    $original = [IO.File]::ReadAllText($Path)
    $content = $original
    for ($i = 0; $i -lt $From.Count; ++$i) {
        $content = $content.Replace($From[$i], $To[$i])
    }
    if ($content.Contains($aliasRoot) -or $content.Contains($aliasForward)) {
        throw "Temporary path reference remains in $(Split-Path -Leaf $Path)."
    }
    if ($content -cne $original) {
        [IO.File]::WriteAllText($Path, $content, [Text.UTF8Encoding]::new($hasBom))
    }
    return $content
}

try {
    # A junction gives Premake an ASCII path without notifying Visual Studio of a new drive.
    $aliasParent = @($env:TEMP, $env:ProgramData) |
        Where-Object { $_ -and $_ -notmatch '[^\x00-\x7F]' -and (Test-Path -LiteralPath $_ -PathType Container) } |
        Select-Object -First 1
    if (-not $aliasParent) {
        throw 'No ASCII directory is available for the temporary project path.'
    }
    $aliasRoot = Join-Path $aliasParent ('KurisuProjectGen-' + [Guid]::NewGuid().ToString('N'))
    $aliasForward = $aliasRoot.Replace('\', '/')
    New-Item -ItemType Junction -Path $aliasRoot -Target $engineRoot | Out-Null
    $aliasCreated = $true

    Push-Location -LiteralPath $aliasRoot
    try {
        & "$aliasRoot\Setup\Build\premake5.exe" --file=Setup/Build/premake5.lua vs2026

        if ($LASTEXITCODE -ne 0) {
            throw "Premake failed: $LASTEXITCODE"
        }
    }
    finally {
        Pop-Location
    }

    $projectDirectory = Join-Path $engineRoot 'Build\Projects'

    Get-ChildItem -LiteralPath $projectDirectory `
        -Filter '*.vcxproj*' -File | ForEach-Object {
        [void](Update-GeneratedFile $_.FullName `
            @("$aliasRoot\", "$aliasForward/", $aliasRoot, $aliasForward) `
            @('$(ProjectDir)..\..\', '$(ProjectDir)../../', '$(ProjectDir)..\..', '$(ProjectDir)../..'))
    }

    if (-not (Test-Path -LiteralPath $solution -PathType Leaf)) {
        throw "Solution was not generated: $solution"
    }

    # Solution paths are relative to the repository, not to ProjectDir.
    $solutionContent = Update-GeneratedFile $solution `
        @("$aliasRoot\", "$aliasForward/") @('', '')

    [xml]$solutionDocument = $solutionContent
    $projectReferences = $solutionDocument.SelectNodes(
        '//Project/@Path | //BuildDependency/@Project')
    foreach ($projectReference in $projectReferences) {
        $projectPath = Join-Path $engineRoot $projectReference.Value
        if (-not (Test-Path -LiteralPath $projectPath -PathType Leaf)) {
            throw "Solution references a missing project: $projectPath"
        }
    }
    Write-Host "Solution: $solution"
    Write-Host 'Open the root Kurisu.slnx in Visual Studio. Project files are under Build\Projects.'
    exit 0
}
catch {
    [Console]::Error.WriteLine("Project generation failed: $($_.Exception.Message)")
    exit 1
}
finally {
    # A non-recursive delete removes the junction created by this run.
    if ($aliasCreated) { [IO.Directory]::Delete($aliasRoot) }
}
