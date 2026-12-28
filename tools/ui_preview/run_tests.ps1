# Runs every test of the UI preview: the web part, then the LCD part (builds the LCD program first).
# Usage: powershell -ExecutionPolicy Bypass -File tools\ui_preview\run_tests.ps1
# Exit code 0 = everything passed. The LCD part is skipped with a clear line only if it cannot be built.
$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
Write-Host "== web part =="
& python -m unittest discover -s (Join-Path $PSScriptRoot "tests")
$web = $LASTEXITCODE
Write-Host "== LCD part =="
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "lcd\run_lcd_tests.ps1")
$lcd = $LASTEXITCODE
if ($web -ne 0) { Write-Host "FAIL: web tests" }
if ($lcd -ne 0) { Write-Host "FAIL: LCD tests" }
if ($web -eq 0 -and $lcd -eq 0) { Write-Host "OK: all preview tests passed"; exit 0 }
exit 1
