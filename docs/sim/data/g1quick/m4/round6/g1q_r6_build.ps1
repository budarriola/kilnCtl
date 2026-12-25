# Builds g1q_r6_direct.c against a thermal_guard.c/.h pair. -GuardDir: directory holding them; -Dev: define DEVBUILD (origin/dev files, no probe fields).
param([Parameter(Mandatory)][string]$GuardDir, [Parameter(Mandatory)][string]$Out, [switch]$Dev, [switch]$R5)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "../../../../../..")).Path
. (Join-Path $root "tools/build_gate.ps1")
Import-KilnVcvarsEnv -Vcvars "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
$ctl = Join-Path $root "firmware/KilnFW/App/drivers/control"
$inc = "/I`"$GuardDir`" /I`"$ctl`" /I`"$root/firmware/KilnFW/App/test`" /I`"$root/firmware/KilnFW/App/drivers`" /I`"$root/firmware/KilnFW/App/include`""
$def = if ($Dev) { "/DDEVBUILD" } elseif ($R5) { "/DR5BUILD" } else { "" }
New-Item -ItemType Directory -Force "$Out.dir" | Out-Null
$cmd = "cl /nologo /O2 /D_CRT_SECURE_NO_WARNINGS $def $inc /Fo`"$Out.dir/`" /Fe`"$Out`" `"$PSScriptRoot\g1q_r6_direct.c`" `"$GuardDir\thermal_guard.c`""
Invoke-KilnGatedCmd -Command $cmd -Label "g1q_r6_direct"
exit $LASTEXITCODE
