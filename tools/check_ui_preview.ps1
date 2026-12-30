# check_ui_preview.ps1 -- the UI preview (tools/ui_preview) must stay unable to reach a kiln and must keep working.
# Web part: tools/ui_preview/tests (test_isolation.py, test_routes.py), on a free loopback port each run, so two runs in different
# worktrees at the same time do not disturb each other. LCD part: tools/ui_preview/lcd/test_lcd.py (builds the LCD program into
# the worktree's own ignored build folder with the MSVC Build Tools, scans its imports, drives it over pipes).
# Exit 0 = pass, 1 = fail, 3 = SKIP (reserved skip status): the LCD part is skipped under -Fast (the build is the cost
# -Fast avoids) and when the MSVC Build Tools or the lvgl source are missing. The web part always runs and fails the check.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$pv = Join-Path $PSScriptRoot "ui_preview"
$lcdTests = Join-Path $root "tools\ui_preview\lcd\run_lcd_tests.ps1"
if (-not (Test-Path (Join-Path $root "tools\ui_preview\run_tests.ps1"))) { Write-Host "FAIL: $pv\run_tests.ps1 missing"; exit 1 }

& python -m unittest discover -s (Join-Path $pv "tests")
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: the UI preview web tests failed"; exit 1 }

$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
if ($env:KILNCTL_CHECKS_FAST) {
    Write-Host "SKIP-FAST: UI preview web tests passed; the LCD program is not built under -Fast." -ForegroundColor Yellow
    exit 3
}
if (-not (Test-Path $vcvars)) {
    Write-Host "SKIP: UI preview web tests passed; no MSVC Build Tools at $vcvars, so the LCD part cannot run." -ForegroundColor Yellow
    exit 3
}
if (-not (Test-Path (Join-Path $root "firmware\KilnFW\components\lvgl\src"))) {
    Write-Host "SKIP: UI preview web tests passed; the lvgl submodule is not checked out, so the LCD part cannot run." -ForegroundColor Yellow
    exit 3
}
& powershell -NoProfile -ExecutionPolicy Bypass -File $lcdTests
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: the UI preview LCD tests failed"; exit 1 }
Write-Host "OK: UI preview tests passed"
exit 0
