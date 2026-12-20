# checkcache: ok
# check_sim_autotune_ab.ps1 -- S4 of docs/AUTOTUNE_ALL_ZONES.md (sec 7.4): the A/B decision gate, fixed 5-scenario subset (the coupled asymmetric preset plus its uncoupled twin: the negative-control pair).
#
# The gate runs ramp_assist ON (RA=1, the firmware default; since the 2026-12-14 stretch cap). RA=0 (freeze-only) is run too and only reported.
# Builds sim_autotune_ab.c (own object dir, /O2) and runs KILN_SIM_AB_SET=check (big_uncoupled = negative control,
# big_uneven_power70 = asymmetric coupled, size_3h_3z_pwr0p7 = size sweep, hold_0p86 = hold-limited), 5 seeds.
#   * the executable's own instrument checks must pass (real thermal_guard canary, matched Ku, coupled vs uncoupled twins, synthetic gate rows);
#   * the CSV is re-evaluated through `sim_autotune_ab --verdict`: exit 2 = instrument invalid (the control shows an M1 win) -> FAIL;
#   * every scenario recorded PASS in baselines/sim_autotune_ab_check.txt must still PASS (a regression of M1 against ORACLE -> FAIL).
# Exit 0 PASS, 1 FAIL, 3 SKIP (no MSVC toolchain). Default run takes a few seconds after the build.
# -KeepCsv <path> copies the run's CSV there (the doctored-CSV negative test starts from it).
# The compile takes a light build-gate slot (tools\build_gate.ps1) only while cl runs, like the other host checks.
# -VerdictCsv <path> evaluates a given CSV instead of running the simulation (negative tests use it with a doctored CSV).
param([string]$VerdictCsv = "", [string]$KeepCsv = "")
$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..")).Path
$testDir = $PSScriptRoot
$driversDir = Join-Path $testDir "..\drivers"
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
if (-not (Test-Path $vcvars)) { Write-Host "SKIP: MSVC toolchain not found ($vcvars)."; exit 3 }

$outDir = Join-Path $testDir "build"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$objDir = Join-Path $testDir "build_sim_autotune_ab_check_obj"
New-Item -ItemType Directory -Force -Path $objDir | Out-Null
. (Join-Path $repoRoot "tools\build_lock.ps1")
. (Join-Path $repoRoot "tools\build_gate.ps1")
$lock = Enter-BuildLock -Name "kilnfw_sim_autotune_ab_check"
try {
    $exe = Join-Path $outDir "kilnctl_sim_autotune_ab_check.exe"
    if (Test-Path $exe) { Remove-Item -Force $exe }
    $src = @(
        (Join-Path $testDir "sim_autotune_ab.c"), (Join-Path $testDir "sim_firing_eval.c"), (Join-Path $testDir "sim_plant.c"), (Join-Path $testDir "sim_kiln_presets.c"),
        (Join-Path $driversDir "control\pid.c"), (Join-Path $driversDir "control\heater_output.c"), (Join-Path $driversDir "control\zone_coupling_solve.c"),
        (Join-Path $driversDir "control\profile_executor_feedforward.c"), (Join-Path $driversDir "control\firing_score.c"),
        (Join-Path $driversDir "control\autotune_allzones_ident.c"), (Join-Path $driversDir "control\thermal_guard.c"), (Join-Path $driversDir "control\tc_lag_comp.c"),
        (Join-Path $driversDir "control\profile_executor_ramp_assist.c"), (Join-Path $driversDir "control\cone_table.c"), (Join-Path $driversDir "control\autotune_boot_pi.c"), (Join-Path $driversDir "control\autotune_boot_pi_wire.c"), (Join-Path $driversDir "control\profile_executor_weak_release.c"), (Join-Path $driversDir "control\witness_cone.c"), (Join-Path $driversDir "control\heatwork_estimator.c")
    )
    $srcQuoted = ($src | ForEach-Object { "`"$_`"" }) -join " "
    $includeDirs = @("stubs", "..\..\..\CommonFW\include", "..\drivers", "..\drivers\bridge", "..\drivers\common", "..\drivers\control", "..\drivers\http", "..\drivers\hw",
        "..\drivers\net", "..\drivers\owners", "..\drivers\persist", "..\drivers\safety", "..\drivers\sim", "..\drivers\ui", "..\..\..\hwAbstraction\esp\spi",
        "..\..\..\hwAbstraction\esp\i2c", "..\..\..\hwAbstraction\esp\uart", "..\..\..\hwAbstraction\interface", "..\..\..\hwAbstraction\host", "..\..\..\hwAbstraction\esp\common") |
        ForEach-Object { Join-Path $testDir $_ }
    $includeArgs = ($includeDirs | ForEach-Object { "/I`"$_`"" }) -join " "
    Import-KilnVcvarsEnv -Vcvars $vcvars
    $q = [char]34
    $rsp = Join-Path $outDir "_check_sim_autotune_ab.rsp"
    Set-Content -Encoding ascii -LiteralPath $rsp ("/nologo /W3 /EHsc /std:c11 /O2 /D_CRT_SECURE_NO_WARNINGS /DKILNCTL_HEAT_ENABLE_TEST_HOOK $includeArgs /Fo:$q$objDir\\$q /Fe:$q$exe$q $srcQuoted")
    $buildOut = Invoke-KilnGatedCmd -Command "cl @$q$rsp$q" -Label "sim_autotune_ab_check" -Lane light
    Remove-Item -Force -ErrorAction SilentlyContinue $rsp
    if (-not (Test-Path $exe)) {
        $buildOut | ForEach-Object { Write-Host $_ }
        if ($buildOut | Where-Object { $_ -match 'error C\d{4}' -or $_ -match 'error LNK\d+' -or $_ -match 'fatal error' }) { Write-Host "FAIL: sim_autotune_ab did not build."; exit 1 }
        Write-Host "SKIP: sim_autotune_ab did not build and the compiler reported no diagnostics."; exit 3
    }

    $csv = Join-Path $env:TEMP ("check_sim_autotune_ab_" + [guid]::NewGuid().ToString("N") + ".csv")
    if ($VerdictCsv) { Copy-Item -LiteralPath $VerdictCsv -Destination $csv }
    else {
        $env:KILN_SIM_AB_SET = "check"; $env:KILN_SIM_AB_SEEDS = "5"; $env:KILN_SIM_AB_CSV = $csv
        $run = & $exe 2>&1
        $runExit = $LASTEXITCODE
        Remove-Item Env:KILN_SIM_AB_SET, Env:KILN_SIM_AB_SEEDS, Env:KILN_SIM_AB_CSV
        if ($KeepCsv -and (Test-Path $csv)) { Copy-Item -LiteralPath $csv -Destination $KeepCsv -Force }
        $run | Where-Object { $_ -match '^(AB_VERDICT|sim_autotune_ab:|FAIL|AB canary|AB Ku)' } | ForEach-Object { Write-Host $_ }
        if ($runExit -ne 0) { $run | Where-Object { $_ -match 'FAIL' } | ForEach-Object { Write-Host $_ }; Write-Host "FAIL: sim_autotune_ab instrument checks exited $runExit."; exit 1 }
    }
    if (-not $VerdictCsv) {
        # RA=0 (freeze-only) is a reported, ungated line: the gate itself runs RA=1, the firmware default (stretch cap, 2026-12-14).
        $csv0 = Join-Path $env:TEMP ("check_sim_autotune_ab_ra0_" + [guid]::NewGuid().ToString("N") + ".csv")
        $env:KILN_SIM_AB_SET = "check"; $env:KILN_SIM_AB_SEEDS = "5"; $env:KILN_SIM_AB_CSV = $csv0; $env:KILN_SIM_AB_RA = "0"
        $null = & $exe 2>&1
        Remove-Item Env:KILN_SIM_AB_SET, Env:KILN_SIM_AB_SEEDS, Env:KILN_SIM_AB_CSV, Env:KILN_SIM_AB_RA
        if (Test-Path $csv0) {
            & $exe --verdict $csv0 2>&1 | Where-Object { $_ -match '^AB_VERDICT' } | ForEach-Object { Write-Host "RA=0 (reported, not gated): $_" }
            Remove-Item -Force -ErrorAction SilentlyContinue $csv0
        } else { Write-Host "RA=0 (reported, not gated): no CSV produced" }
    }
    $ver = & $exe --verdict $csv 2>&1
    $verExit = $LASTEXITCODE
    Remove-Item -Force -ErrorAction SilentlyContinue $csv
    $ver | ForEach-Object { Write-Host $_ }
    if ($verExit -eq 2) { Write-Host "FAIL: the instrument is invalid (the negative control shows an M1 win, or a preset has no ORACLE rows); the gate result cannot be trusted."; exit 1 }
    if ($verExit -ge 3) { Write-Host "FAIL: verdict evaluation exited $verExit."; exit 1 }
    $now = @{}
    foreach ($l in $ver) { if ($l -match '^AB_VERDICT\s+(\S+)\s+\[\w+\s*\]\s+(PASS|FAIL|NA|INVALID)') { $now[$Matches[1]] = $Matches[2] } }
    $bad = 0
    foreach ($l in Get-Content (Join-Path $testDir "baselines\sim_autotune_ab_check.txt")) {
        if ($l -match '^\s*#' -or $l.Trim() -eq "") { continue }
        $p = $l.Trim() -split '\s+'
        $got = if ($now.ContainsKey($p[0])) { $now[$p[0]] } else { "MISSING" }
        if ($p[1] -eq "PASS" -and $got -ne "PASS") { Write-Host "FAIL: $($p[0]) was PASS in the baseline, now $got (M1 regressed against ORACLE)"; $bad++ }
        elseif ($p[1] -eq "FAIL" -and $got -eq "PASS") { Write-Host "NOTE: $($p[0]) is now PASS (baseline FAIL): update baselines\sim_autotune_ab_check.txt" }
        elseif ($got -eq "MISSING") { Write-Host "FAIL: $($p[0]) missing from the verdict"; $bad++ }
    }
    if ($bad) { exit 1 }
    Remove-Item -Force -ErrorAction SilentlyContinue $exe
    Write-Host "PASS: sim_autotune_ab check subset: instrument valid, no scenario regressed against the baseline. Elapsed $($sw.Elapsed.TotalSeconds.ToString('F1'))s."
    exit 0
} finally { Exit-BuildLock -Lock $lock }
