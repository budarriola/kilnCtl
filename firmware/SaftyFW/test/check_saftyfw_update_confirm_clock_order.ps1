# Thin wrapper so run_all_checks.ps1's check_*.ps1 glob runs the .py (source-text check, never SKIPs).
$ErrorActionPreference = "Stop"
$script = Join-Path $PSScriptRoot "check_saftyfw_update_confirm_clock_order.py"
if (-not (Test-Path $script)) {
    Write-Host "check_saftyfw_update_confirm_clock_order: FAIL -- $script is missing"
    exit 1
}
& python $script
exit $LASTEXITCODE
