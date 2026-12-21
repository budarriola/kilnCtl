# Builds and runs sim_rtct_study.c (package rtct phase 1 measurement harness; not in the check suite).
param([string]$OutDir = "")
$ErrorActionPreference = "Stop"
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
$t = $PSScriptRoot
$d = Join-Path $t "..\drivers"
if (-not $OutDir) { $OutDir = Join-Path $t "build" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$inc = @("stubs","..\..\..\CommonFW\include","..\drivers","..\drivers\bridge","..\drivers\common","..\drivers\control","..\drivers\http","..\drivers\hw","..\drivers\net","..\drivers\owners","..\drivers\persist","..\drivers\safety","..\drivers\sim","..\drivers\ui","..\drivers\update","..\..\..\hwAbstraction\esp\spi","..\..\..\hwAbstraction\esp\i2c","..\..\..\hwAbstraction\esp\uart","..\..\..\hwAbstraction\interface","..\..\..\hwAbstraction\host","..\..\..\hwAbstraction\esp\common") | ForEach-Object { "/I`"$(Join-Path $t $_)`"" }
$cmd = "`"$vcvars`" x64 >nul && cl /nologo /W3 /EHsc /std:c11 /O2 $($inc -join ' ') /Fo:`"$OutDir\\`" /Fe:`"$OutDir\sim_rtct_study.exe`" `"$t\sim_rtct_study.c`" `"$t\sim_plant.c`" `"$t\sim_kiln_presets.c`" `"$d\control\thermal_guard.c`" `"$d\control\heater_output.c`" `"$d\control\ridethru_window.c`""
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed" }
& "$OutDir\sim_rtct_study.exe"
