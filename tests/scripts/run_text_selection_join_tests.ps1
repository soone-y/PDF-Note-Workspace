[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$output = Join-Path $repo ('out/tests/text_selection_join/' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $output | Out-Null
$exe = Join-Path $output 'text_selection_join_tests.exe'
. (Join-Path $PSScriptRoot "test_build_cache.ps1")
Invoke-TestBuild -Name 'text_selection_join_tests' -RepoRoot $repo -Compiler (Get-Command g++ -ErrorAction Stop).Source `
    -CxxFlags @('-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-Isrc', '-Ithird_party/pdfium/include') `
    -Sources @('tests/unit/text_selection_join_tests.cpp') `
    -LinkArguments @('-static-libgcc', '-static-libstdc++') -Output $exe
& $exe *> (Join-Path $output 'result.log')
$result = $LASTEXITCODE
Get-Content -LiteralPath (Join-Path $output 'result.log')
Write-Host "Evidence: $output"
if ($result -ne 0) { throw "Text selection join tests failed: $result" }
