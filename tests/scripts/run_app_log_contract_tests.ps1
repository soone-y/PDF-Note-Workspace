[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$uiAutomationScript = Join-Path $PSScriptRoot "run_ui_automation_fault_tests.ps1"
if (-not (Test-Path -LiteralPath $uiAutomationScript)) {
    throw "Missing app-log automation script: $uiAutomationScript"
}

Write-Host "Running app-log contract tests..." -ForegroundColor Cyan
& (Join-Path $PSScriptRoot "run_bounded_log_tests.ps1")
if (-not $?) { throw "Bounded diagnostic log tests failed." }
# The sound log records what this filter could not silence.
& (Join-Path $PSScriptRoot "run_silent_input_filter_tests.ps1")
if (-not $?) { throw "Silent input filter tests failed." }
& $uiAutomationScript -LogContractOnly
if (-not $?) {
    throw "app-log contract tests failed."
}

Write-Host "All app-log contract tests passed." -ForegroundColor Green
