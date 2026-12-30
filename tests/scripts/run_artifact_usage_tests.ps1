[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$outputDir = Join-Path $repoRoot "out/tests"
New-Item -ItemType Directory -Force -Path $outputDir | Out-Null
. (Join-Path $PSScriptRoot 'test_build_cache.ps1')
$compiler = (Get-Command g++ -ErrorAction Stop).Source
$testExe = Join-Path $outputDir "artifact_usage_tests.exe"
Invoke-TestBuild -Name "artifact_usage_tests" -RepoRoot $repoRoot -Compiler $compiler `
    -CxxFlags @("-std=c++17", "-Wall", "-Wextra", "-Werror", "-Isrc") `
    -Sources @("tests/unit/artifact_usage_tests.cpp", "src/diagnostics/artifact_usage.cpp") `
    -LinkArguments @("-static-libgcc", "-static-libstdc++") -Output $testExe
Push-Location $repoRoot
try {
    & $testExe
    if ($LASTEXITCODE -ne 0) { throw "Artifact capacity tests failed." }
} finally { Pop-Location }
