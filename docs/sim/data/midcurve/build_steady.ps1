# builds steady.exe; needs a host-test output dir that holds host_tests_common_flags.rsp (build_host_tests.ps1 -Only sim_tube_study -OutDir <dir>)
param([string]$RspDir, [string]$OutDir)
$env:PATH = "C:\Program Files (x86)\Microsoft Visual Studio\Installer;" + $env:PATH
$vc = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
$d = $PSScriptRoot; $t = (Resolve-Path "$PSScriptRoot\..\..\..\..\firmware\KilnFW\App\test").Path
New-Item -ItemType Directory -Force $OutDir | Out-Null
cmd /c "`"$vc`" x64 >nul && cd /d $OutDir && cl @$RspDir\host_tests_common_flags.rsp /std:c11 /I$t /O2 /D_CRT_SECURE_NO_WARNINGS $d\steady.c /Fe:steady.exe"
