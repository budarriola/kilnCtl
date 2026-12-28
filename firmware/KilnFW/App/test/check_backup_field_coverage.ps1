# check_backup_field_coverage.ps1 -- wrapper so the check_*.ps1 glob picks up backup_field_coverage_check.py: every stored
# zones-config field must be written by backup_export.c or be excluded with a reason.
# Usage: powershell -File firmware\KilnFW\App\test\check_backup_field_coverage.ps1
$ErrorActionPreference = "Stop"

$testDir = $PSScriptRoot
$checkScript = Join-Path $testDir "backup_field_coverage_check.py"
$repoRoot = (Resolve-Path (Join-Path $testDir "..\..\..\..")).Path

$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) {
    $python = Get-Command python3 -ErrorAction SilentlyContinue
}
if (-not $python) {
    Write-Host "BACKUP FIELD COVERAGE CHECK: python not found on PATH." -ForegroundColor Red
    Write-Host "  FAILED, NOT SKIPPED -- this environment is expected to have Python." -ForegroundColor Red
    exit 1
}

& $python.Source $checkScript $repoRoot
exit $LASTEXITCODE
