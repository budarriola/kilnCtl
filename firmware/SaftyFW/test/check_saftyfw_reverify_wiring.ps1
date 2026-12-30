# check_saftyfw_reverify_wiring.ps1 -- thin wrapper so run_all_checks.ps1's check_*.ps1 glob picks up
# check_saftyfw_reverify_wiring.py (source-order pins for the sensor_reverify latch wiring).
$ErrorActionPreference = "Stop"
$script = Join-Path $PSScriptRoot "check_saftyfw_reverify_wiring.py"
if (-not (Test-Path $script)) {
    Write-Host "check_saftyfw_reverify_wiring: FAIL -- $script is missing"
    exit 1
}
& python $script
exit $LASTEXITCODE
