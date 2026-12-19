# check_saftyfw_bench_marker.ps1 -- proves the bench-only marker chain:
# gen_build_info.cmake emits SAFTYFW_BENCH_ONLY_OPTIONS 0 with no option and 1
# (with the names) when one is on, and refuse_bench_only_image.cmake (included by
# KilnFW's embed step) FATAL_ERRORs on 1, on a missing marker and a missing header.
$ErrorActionPreference = "Stop"
$saftyDir = Resolve-Path (Join-Path $PSScriptRoot "..")
$gen = Join-Path $saftyDir "tools\gen_build_info.cmake"
$guard = Join-Path $saftyDir "tools\refuse_bench_only_image.cmake"
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("benchmarker_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmp | Out-Null
function Fail([string]$m) { Write-Host "FAILED: $m" -ForegroundColor Red; Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue; exit 1 }
# A clean throwaway git repo as PROJECT_ROOT so the dirty flag is 0 unless the bench marker forces it.
$repo = Join-Path $tmp "repo"; New-Item -ItemType Directory -Path $repo | Out-Null
$ErrorActionPreference = "Continue"
& git -C $repo init -q 2>&1 | Out-Null
"x" | Set-Content (Join-Path $repo "f.txt")
& git -C $repo add f.txt 2>&1 | Out-Null
& git -C $repo -c user.name=t -c user.email=t@t commit -qm init 2>&1 | Out-Null
$ErrorActionPreference = "Stop"
function Gen([string]$on, [string]$name) {
    $out = Join-Path $tmp $name
    $a = @("-DOUT=$out", "-DPROJECT_ROOT=$repo", "-DTHIS_PROJECT_DIR=$repo")
    if ($on -ne "") { $a += "-DBENCH_ONLY_ON=$on" }
    $a += @("-P", $gen)
    & cmake @a | Out-Null
    if ($LASTEXITCODE -ne 0) { Fail "gen_build_info.cmake failed" }
    return $out
}
function Guard([string]$hdr) {
    $ErrorActionPreference = "Continue"
    & cmake "-DCHECK_HEADER=$hdr" -P $guard 2>&1 | Out-Null
    return $LASTEXITCODE
}
$clean = Gen "" "clean.h"
$bench = Gen "SAFTYFW_THERMO_ASSUME_DRDY" "bench.h"
if ((Get-Content -Raw $clean) -notmatch '#define SAFTYFW_BENCH_ONLY_OPTIONS 0') { Fail "clean header lacks marker 0" }
if ((Get-Content -Raw $bench) -notmatch '#define SAFTYFW_BENCH_ONLY_OPTIONS 1') { Fail "bench header lacks marker 1" }
if ((Get-Content -Raw $bench) -notmatch '#define SAFTYFW_GIT_DIRTY 1') { Fail "bench header must report dirty=1 so the ESP auto-update replaces it" }
if ((Get-Content -Raw $bench) -notmatch 'OPTION_NAMES "SAFTYFW_THERMO_ASSUME_DRDY"') { Fail "bench header lacks option name" }
foreach ($o in "SAFTYFW_ENABLE_USB_STDIO", "SAFTYFW_HONOR_SIM_PLANT", "SAFTYFW_THERMO_ASSUME_DRDY") {
    $h = Gen $o ("only_" + $o + ".h")
    if ((Get-Content -Raw $h) -notmatch '#define SAFTYFW_BENCH_ONLY_OPTIONS 1') { Fail "$o alone did not set the marker" }
    if ((Get-Content -Raw $h) -notmatch '#define SAFTYFW_GIT_DIRTY 1') { Fail "$o alone did not report dirty=1" }
    if ((Guard $h) -eq 0) { Fail "guard accepted a header built with only $o" }
}
if ((Get-Content -Raw $clean) -notmatch '#define SAFTYFW_GIT_DIRTY 0') { Fail "clean header in a clean repo must report dirty=0" }
if ((Guard $clean) -ne 0) { Fail "guard rejected a clean header" }
if ((Guard $bench) -eq 0) { Fail "guard accepted a bench-only header" }
$nomark = Join-Path $tmp "nomark.h"; "#define SAFTYFW_GIT_COMMIT `"x`"" | Set-Content $nomark
if ((Guard $nomark) -eq 0) { Fail "guard accepted a header with no marker" }
if ((Guard (Join-Path $tmp "absent.h")) -eq 0) { Fail "guard accepted a missing header" }
# the option list in CMakeLists must name every bench-only option
$cm = Get-Content -Raw (Join-Path $saftyDir "CMakeLists.txt")
foreach ($o in "SAFTYFW_ENABLE_USB_STDIO", "SAFTYFW_THERMO_ASSUME_DRDY", "SAFTYFW_HONOR_SIM_PLANT") {
    if ($cm -notmatch "foreach\(_opt[^)]*$o") { Fail "CMakeLists bench-only list omits $o" }
}
# KilnFW embed step must call the guard
$kf = Get-Content -Raw (Join-Path $saftyDir "..\KilnFW\App\drivers\CMakeLists.txt")
if ($kf -notmatch 'kilnctl_refuse_bench_only_saftyfw\(') { Fail "KilnFW embed step does not call the bench-only guard" }
Remove-Item -Recurse -Force $tmp
Write-Host "PASS: bench-only marker emitted, guard refuses it, KilnFW embed step calls the guard" -ForegroundColor Green
exit 0
