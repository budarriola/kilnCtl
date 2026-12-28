# Builds the LCD preview and runs its tests (isolation scan, protocol, touch path, page walk, speed/pause, C/F, actions).
# Usage: powershell -ExecutionPolicy Bypass -File run_lcd_tests.ps1 [-Out <png folder>] [-Scenarios <dir>]
param([string]$Out = "", [string]$Scenarios = "")
$ErrorActionPreference = "Stop"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "build_lcd.ps1")
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: build failed"; exit 1 }
$args2 = @((Join-Path $PSScriptRoot "test_lcd.py"))
if ($Out) { $args2 += @("--out", $Out) }
if ($Scenarios) { $args2 += @("--scenarios", $Scenarios) }
& python @args2
exit $LASTEXITCODE
