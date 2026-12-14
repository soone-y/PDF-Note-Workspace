[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$outputDir = Join-Path $repoRoot "out/tests"
New-Item -ItemType Directory -Force -Path $outputDir | Out-Null
$compiler = (Get-Command g++ -ErrorAction Stop).Source
$testExe = Join-Path $outputDir "silent_input_filter_tests.exe"
& $compiler -std=c++17 -Wall -Wextra -Werror -static-libgcc -static-libstdc++ -municode -I (Join-Path $repoRoot "src") `
    (Join-Path $repoRoot "tests/unit/silent_input_filter_tests.cpp") -luser32 -o $testExe
if ($LASTEXITCODE -ne 0) { throw "Silent input filter test compilation failed." }
& $testExe
if ($LASTEXITCODE -ne 0) { throw "Silent input filter tests failed." }

# Edit-control beep guard: silent when it works (the beep reaches a no-op).
$guardExe = Join-Path $outputDir "edit_beep_guard_tests.exe"
& $compiler -std=c++17 -Wall -Wextra -Werror -static-libgcc -static-libstdc++ -municode -I (Join-Path $repoRoot "src") `
    (Join-Path $repoRoot "tests/unit/edit_beep_guard_tests.cpp") -luser32 -o $guardExe
if ($LASTEXITCODE -ne 0) { throw "Edit beep guard test compilation failed." }
& $guardExe
if ($LASTEXITCODE -ne 0) { throw "Edit beep guard tests failed." }
