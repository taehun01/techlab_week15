$ErrorActionPreference = 'Stop'
$scriptPath = Join-Path $PSScriptRoot 'VerifyPhotoPuzzleSceneMigration.mjs'
& node $scriptPath @args
exit $LASTEXITCODE
