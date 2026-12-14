[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$uiAutomationScript = Join-Path $PSScriptRoot "run_ui_automation_fault_tests.ps1"
if (-not (Test-Path -LiteralPath $uiAutomationScript)) {
    throw "Missing workspace configuration recovery automation script: $uiAutomationScript"
}

Write-Host "Running settings-file salvage unit tests..." -ForegroundColor Cyan
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$salvageOutput = Join-Path $repoRoot ('out/tests/json_salvage/' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $salvageOutput | Out-Null
$salvageExe = Join-Path $salvageOutput 'json_salvage_tests.exe'
. (Join-Path $PSScriptRoot 'test_build_cache.ps1')
Invoke-TestBuild -Name 'json_salvage_tests' -RepoRoot $repoRoot -Compiler (Get-Command g++ -ErrorAction Stop).Source `
    -Sources @('tests/unit/json_salvage_tests.cpp', 'src/core/json_salvage.cpp', 'src/core/json_fields.cpp') `
    -CxxFlags @('-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-Isrc') `
    -LinkArguments @('-static-libgcc', '-static-libstdc++') -Output $salvageExe
& $salvageExe
if ($LASTEXITCODE -ne 0) { throw "Settings-file salvage unit tests failed: $LASTEXITCODE" }

Write-Host "Running workspace configuration recovery tests..." -ForegroundColor Cyan
& $uiAutomationScript -ConfigRecoveryOnly
if (-not $?) {
    throw "workspace configuration recovery tests failed."
}

Write-Host "All workspace configuration recovery tests passed." -ForegroundColor Green
