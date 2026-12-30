[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$outDir = Join-Path $repoRoot "out\tests"
$exe = Join-Path $outDir "input_boundary_tests.exe"
$selfCheckExe = Join-Path $outDir "guarded_heap_self_check.exe"
$compiler = Get-Command g++ -ErrorAction SilentlyContinue
if (-not $compiler) { throw "g++ not found in PATH." }

New-Item -ItemType Directory -Force -Path $outDir | Out-Null
. (Join-Path $PSScriptRoot "test_build_cache.ps1")
$checked = @("-std=gnu++17", "-O1", "-Wall", "-D_GLIBCXX_ASSERTIONS", "-fsanitize=undefined",
    "-fno-sanitize=alignment,vptr", "-fsanitize-trap=undefined", "-Isrc", "-Ithird_party/pdfium/include")
$guard = @("-static", "-Wl,--wrap=malloc,--wrap=calloc,--wrap=free,--wrap=realloc")

function Invoke-Guarded {
    param([Parameter(Mandatory)][string]$FilePath, [string]$Arguments = "")
    $startInfo = [System.Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $FilePath
    $startInfo.Arguments = $Arguments
    $startInfo.WorkingDirectory = $repoRoot
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $process = [System.Diagnostics.Process]::Start($startInfo)
    if (-not $process.WaitForExit(120000)) {
        $process.Kill()
        $process.WaitForExit()
        throw "$(Split-Path -Leaf $FilePath) timed out after 120 seconds"
    }
    return $process.ExitCode
}

Push-Location -LiteralPath $repoRoot
try {
    # The guard itself must stop each kind of bad access, or a pass means nothing.
    Invoke-TestBuild -Name "guarded_heap_self_check" -RepoRoot $repoRoot -Compiler $compiler.Source `
        -CxxFlags @("-std=gnu++17", "-O0", "-Wall") `
        -Sources @("tests/unit/guarded_heap.cpp", "tests/unit/guarded_heap_self_check.cpp") `
        -LinkArguments $guard -Output $selfCheckExe
    if ((Invoke-Guarded -FilePath $selfCheckExe -Arguments "none") -ne 0) { throw "guarded heap rejects valid access" }
    foreach ($fault in @("read-past", "write-past", "after-free", "double-free")) {
        if ((Invoke-Guarded -FilePath $selfCheckExe -Arguments $fault) -eq 0) { throw "guarded heap missed: $fault" }
    }

    Invoke-TestBuild -Name "input_boundary_tests" -RepoRoot $repoRoot -Compiler $compiler.Source `
        -CxxFlags $checked `
        -Sources @("tests/unit/guarded_heap.cpp", "tests/unit/input_boundary_tests.cpp", "src/clrop/json.cpp",
            "src/core/json_fields.cpp", "src/core/json_salvage.cpp", "src/note/note_load_decode.cpp",
            "src/note/note_load_policy.cpp", "src/note/note_external_change.cpp",
            "src/readonly_viewer/mermaid_subset_parser.cpp") `
        -LinkArguments ($guard + @("-lgdi32", "-luser32", "-lz")) -Output $exe
    $exitCode = Invoke-Guarded -FilePath $exe
    if ($exitCode -ne 0) { throw "input boundary test failed (exit=$exitCode)" }
    Write-Host "Input boundary tests passed." -ForegroundColor Green
}
finally {
    Pop-Location
}
