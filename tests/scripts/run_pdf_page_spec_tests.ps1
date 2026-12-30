[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$output = Join-Path $repoRoot ('out/tests/pdf_page_spec/' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $output | Out-Null
$testExe = Join-Path $output 'pdf_page_spec_tests.exe'
. (Join-Path $PSScriptRoot 'test_build_cache.ps1')
Push-Location -LiteralPath $repoRoot
try {
    & python tools/localization/generate_locale_catalog.py --locale ja --ja locales/ja.json --localized locales/ja.json `
        --output (Join-Path $output 'locale_catalog.generated.h') --report (Join-Path $output 'locale_report.json')
    if ($LASTEXITCODE -ne 0) { throw 'PDF page spec test locale generation failed.' }
} finally { Pop-Location }
Invoke-TestBuild -Name 'pdf_page_spec_tests' -RepoRoot $repoRoot -Compiler (Get-Command g++ -ErrorAction Stop).Source `
    -Sources @('tests/unit/pdf_page_spec_tests.cpp', 'src/file_output/pdf_page_spec.cpp', 'src/core/localization.cpp') `
    -CxxFlags @('-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-Isrc', "-I$output") `
    -LinkArguments @('-static-libgcc', '-static-libstdc++') -Output $testExe
$resultLog = Join-Path $output 'result.log'
& $testExe *> $resultLog
$testExit = $LASTEXITCODE
Get-Content -LiteralPath $resultLog
Write-Host "Evidence: $output"
if ($testExit -ne 0) { throw "PDF page spec tests failed: $testExit" }
