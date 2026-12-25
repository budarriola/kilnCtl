# Builds sim_lowhold_minon.c (LOWHOLD-MINON study driver; not in the check suite). Link set = the sim_firing_eval executable's.
# The minimum on-time switch lives in a scratch patch of heater_output.c (docs/sim/data/lowhold_minon/heater_output_lhm_scratch.patch.txt);
# without it the exe behaves as production and KILN_LHM_MINON_MS is ignored.
param([string]$OutDir = "")
$ErrorActionPreference = "Stop"
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
$t = $PSScriptRoot
$d = Join-Path $t "..\drivers"
if (-not $OutDir) { $OutDir = Join-Path $t "build" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$inc = @("stubs","..\..\..\CommonFW\include","..\drivers","..\drivers\bridge","..\drivers\common","..\drivers\control","..\drivers\http","..\drivers\hw","..\drivers\net","..\drivers\owners","..\drivers\persist","..\drivers\safety","..\drivers\sim","..\drivers\ui","..\drivers\update","..\..\..\hwAbstraction\esp\spi","..\..\..\hwAbstraction\esp\i2c","..\..\..\hwAbstraction\esp\uart","..\..\..\hwAbstraction\interface","..\..\..\hwAbstraction\host","..\..\..\hwAbstraction\esp\common") | ForEach-Object { "/I`"$(Join-Path $t $_)`"" }
$c = "control"
$srcs = @("$t\sim_lowhold_minon.c","$t\sim_firing_eval.c","$d\$c\tc_lag_comp.c","$t\sim_plant.c","$t\sim_kiln_presets.c","$d\$c\pid.c","$d\$c\heater_output.c","$d\$c\zone_coupling_solve.c","$d\$c\profile_executor_feedforward.c","$d\$c\firing_score.c","$d\$c\profile_executor_ramp_assist.c","$d\$c\thermal_guard.c","$d\$c\cone_table.c","$d\$c\autotune_boot_pi.c","$d\$c\autotune_boot_pi_wire.c","$d\$c\profile_executor_weak_release.c","$d\$c\witness_cone.c","$d\$c\heatwork_estimator.c") | ForEach-Object { "`"$_`"" }
$cmd = "`"$vcvars`" x64 >nul && cl /nologo /W3 /EHsc /std:c11 /O2 $($inc -join ' ') /Fo:`"$OutDir\\`" /Fe:`"$OutDir\sim_lowhold_minon.exe`" $($srcs -join ' ')"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed" }
