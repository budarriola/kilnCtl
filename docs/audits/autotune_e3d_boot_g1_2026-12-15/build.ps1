# Builds e3d_study.exe (E3d study harness, host only, not part of the host suite).
# Usage: powershell -ExecutionPolicy Bypass -File build.ps1 [-Out <dir>]   (default <this dir>\build)
# Needs the worktree's firmware tree two levels above docs/ (this file lives in docs/audits/autotune_e3d_boot_g1_2026-12-15/).
param([string]$Out = "")
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $here "..\..\..")).Path
if (-not $Out) { $Out = Join-Path $here "build" }
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
$cmd = "set `"PATH=%PATH%;C:\Program Files (x86)\Microsoft Visual Studio\Installer`" && call `"$vcvars`" x64 >nul && set"
$lines = & cmd.exe /c $cmd
foreach ($line in $lines) { $eq = $line.IndexOf("="); if ($eq -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $eq), $line.Substring($eq + 1), "Process") } }
$fw = Join-Path $repo "firmware"; $app = "$fw\KilnFW\App"; $test = "$app\test"; $drv = "$app\drivers"; $c = "$drv\control"
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$inc = @("$test\stubs", "$fw\CommonFW\include", $drv) + @("bridge","common","control","http","hw","net","owners","persist","safety","sim","ui","update" | ForEach-Object { "$drv\$_" }) +
       @("esp\spi","esp\i2c","esp\uart","interface","host","esp\common" | ForEach-Object { "$fw\hwAbstraction\$_" })
$rsp = @("/nologo", "/MP4", "/W3", "/we4013", "/EHsc", "/DKILNCTL_HEAT_ENABLE_TEST_HOOK", "/D_CRT_SECURE_NO_WARNINGS") + ($inc | ForEach-Object { "/I`"$_`"" })
[System.IO.File]::WriteAllText("$Out\flags.rsp", ($rsp -join "`r`n"), (New-Object System.Text.UTF8Encoding($false)))
$cl = "cl @`"$Out\flags.rsp`" /std:c11 /O2 /Fo:`"$Out\\`" /Fe:`"$Out\e3d_study.exe`" `"$here\e3d_study.c`" `"$test\sim_firing_eval.c`" `"$test\sim_plant.c`" `"$test\sim_kiln_presets.c`" " +
      "`"$c\pid.c`" `"$c\heater_output.c`" `"$c\zone_coupling_solve.c`" `"$c\profile_executor_feedforward.c`" `"$c\firing_score.c`" `"$c\autotune_allzones_ident.c`" `"$c\thermal_guard.c`" `"$c\tc_lag_comp.c`" `"$c\profile_executor_ramp_assist.c`" `"$c\cone_table.c`""
& cmd.exe /c $cl
"EXIT $LASTEXITCODE"
