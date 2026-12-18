[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'app_test_desktop.ps1')
if (Invoke-AppTestDesktop -ScriptPath $PSCommandPath -Parameters $PSBoundParameters) { return }
. (Join-Path $PSScriptRoot 'test_build_cache.ps1')
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$out = Join-Path $root ('out/tests/annotation_interaction/' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $out | Out-Null
Write-Host "Annotation interaction evidence: $out"
# Recompile the affected production units. Link all other dependencies from
# the local Japanese Full build without modifying the build or its response.
$original = Get-Content -LiteralPath (Join-Path $root 'out/obj/link_args.rsp')
if ($original[0] -ne '"-o"') { throw 'Unexpected Full build response' }
$remaining = @($original | Select-Object -Skip 2)
foreach ($name in @('src_pdf_view_pdf_view','src_pdf_view_annotation_edit','src_file_output_file_output','src_clrop_bridge')) {
    $pattern = '[/\\]' + $name + '\.o"?$'
    if (@($remaining -match $pattern).Count -ne 1) { throw "Expected one object for $name" }
    $remaining = @($remaining -notmatch $pattern)
}
$rsp = Join-Path $out 'link.rsp'
[IO.File]::WriteAllLines($rsp, [string[]]$remaining, [Text.UTF8Encoding]::new($false))
$exe = Join-Path $out 'annotation_interaction.exe'
$sources = @('tests/unit/annotation_interaction_app_tests.cpp', 'tests/unit/annotation_raster_test.cpp',
             'src/pdf_view/annotation_edit.cpp', 'src/clrop/bridge.cpp')
$flags = @('-std=c++17','-O2','-Wall','-Wextra','-Wno-unused-parameter','-municode',
           '-Isrc','-Ithird_party/pdfium/include','-Ithird_party','-DPDF_NOTE_ENABLE_UI_AUTOMATION=0')
Push-Location $root
try {
    Invoke-TestBuild -Name 'annotation_interaction' -RepoRoot $root -Compiler (Get-Command g++).Source `
        -CxxFlags $flags -Sources $sources -LinkArguments @("@$rsp",'-mconsole') -Output $exe
} finally { Pop-Location }
$previousPath = $env:PATH
Push-Location $out
try {
    $env:PATH = "$(Join-Path $root 'out/bin');$previousPath"
    & $exe *> result.log
    $code = $LASTEXITCODE
    $log = Get-Content -Raw -LiteralPath 'result.log'
    Write-Host $log
    if ($code -ne 0 -or $log -notmatch 'PASS annotation interactions:') {
        throw "Annotation interaction test failed (exit=$code). See $out/result.log"
    }
} finally {
    $env:PATH = $previousPath
    Pop-Location
}
