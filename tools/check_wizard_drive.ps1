# check_wizard_drive.ps1 -- drives the REAL wizard/login handlers and the REAL page scripts against each other (WIZDRIVE).
#
# What it does (core part needs only node and the MSVC build tools, no browser):
#   1. builds the loopback host program firmware\KilnFW\App\test\test_wizdrive_host.c (real zones, readiness, settings,
#      login, two-factor, factory reset, safety commissioning, start/stop handlers on the real stores, a small fake safety
#      processor, bound to 127.0.0.1 ONLY) with tools\wizdrive\build.cmd;
#   2. node: test_number_comma.js (the comma helper at the end of app.js + every page with a number field loads app.js);
#   3. node: drive_blank.mjs (blank board and after the real factory reset: first zone save, one and three zones),
#      drive_wizard.mjs (blank board to an accepted start, CT / no CT / safety TC as a zone, reload, double click),
#      drive_totp.mjs (two-factor and forgotten password with a real HMAC-SHA1 code and a synced clock);
#   4. only when Microsoft Edge is installed (and not -SkipBrowser): comma_field.mjs (events, undo, paste in headless Edge) and page_save_guard.mjs (the real timings page: a number that reads two ways is never left out of a save), walk_blank.mjs (the real wizard page from a blank kiln to "Setup complete": one zone in F, three zones in F with one on the safety thermocouple and the unit used without a reload, two zones plus an on/off zone in C) and walk_configured.mjs (a set-up kiln: Save in every step untouched leaves the store bit-identical and the ceiling equal; interrupted and resumed).
# Limits: the executor in the host program is a stand-in (applies the readiness interlock, then says "running"); the Pico is
# a model with every no-safe-default field unset (see wizdrive_pico_fake.c). Target budget: under 2 minutes.
# Exit: 0 pass, 1 fail, 3 SKIP (node or the MSVC build tools missing).
param([switch]$SkipBrowser, [string]$OutDir)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$t0 = Get-Date
$testDir = Join-Path $repo 'firmware\KilnFW\App\test'
$wiz = Join-Path $repo 'tools\wizdrive'
$node = Get-Command node -ErrorAction SilentlyContinue
if ($null -eq $node) { Write-Output 'SKIP: node is not installed.'; exit 3 }
if (-not (Test-Path 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat')) { Write-Output 'SKIP: the MSVC build tools are not installed.'; exit 3 }

# The host program must listen on loopback only.
$src = Get-Content -Raw (Join-Path $testDir 'test_wizdrive_host.c')
if ($src -notmatch 'INADDR_LOOPBACK' -or $src -match 'INADDR_ANY') { Write-Output 'FAIL: test_wizdrive_host.c must bind INADDR_LOOPBACK only.'; exit 1 }

if (-not $OutDir) { $OutDir = Join-Path ([IO.Path]::GetTempPath()) ('wizdrive_check_' + [Guid]::NewGuid().ToString('N').Substring(0, 8)) }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
. (Join-Path $PSScriptRoot 'build_gate.ps1')
try {
    # The compile flags file is written by any host-test build; make it if this tree has none yet.
    $rsp = Join-Path $testDir 'build\host_tests_common_flags.rsp'
    if (-not (Test-Path $rsp)) {
        Write-Output 'building the common flags file (one host-test build) ...'
        $flagsDir = Join-Path $OutDir 'flags'
        & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $testDir 'build_host_tests.ps1') -OutDir $flagsDir -Only 'backup_real_stores' | Out-Null
        $rsp = Join-Path $flagsDir 'host_tests_common_flags.rsp'
        if (-not (Test-Path $rsp)) { Write-Output 'FAIL: host_tests_common_flags.rsp was not produced.'; exit 1 }
    }
    $buildDir = Join-Path $OutDir 'host'
    $buildCmd = '"' + (Join-Path $wiz 'build.cmd') + '" "' + $buildDir + '" "' + $rsp + '" > "' + (Join-Path $OutDir 'build.log') + '" 2>&1'
    Invoke-KilnGatedCmd -Command ('"' + $buildCmd + '"') -Label 'wizdrive host'
    $exe = Join-Path $buildDir 'wizdrive_host.exe'
    if (-not (Test-Path $exe)) { Write-Output 'FAIL: the host program did not build (see build.log):'; Get-Content (Join-Path $OutDir 'build.log') | Select-String 'error' | Select-Object -First 12 | ForEach-Object { Write-Output $_.Line }; exit 1 }
    $t1 = Get-Date

    $runs = @(
        @{ n = 'number comma (node)';       a = @((Join-Path $testDir 'test_number_comma.js')) },
        @{ n = 'blank board / factory reset'; a = @((Join-Path $wiz 'drive_blank.mjs'), $exe) },
        @{ n = 'wizard to accepted start';  a = @((Join-Path $wiz 'drive_wizard.mjs'), $exe) },
        @{ n = 'already configured kiln, untouched saves'; a = @((Join-Path $wiz 'drive_configured.mjs'), $exe) },
        @{ n = 'two-factor / forgotten password'; a = @((Join-Path $wiz 'drive_totp.mjs'), $exe) }
    )
    $edge = 'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe'
    if (-not $SkipBrowser -and (Test-Path $edge)) { $runs += @{ n = 'comma field in Edge'; a = @((Join-Path $wiz 'comma_field.mjs')) }; $runs += @{ n = 'real timings page save guard in Edge'; a = @((Join-Path $wiz 'page_save_guard.mjs')) }; $runs += @{ n = 'setup wizard walks in Edge: blank kiln (one zone F, three zones F, on/off zone C)'; a = @((Join-Path $wiz 'walk_blank.mjs'), $exe) }; $runs += @{ n = 'setup wizard walks in Edge: set-up kiln untouched saves, interrupted and resumed'; a = @((Join-Path $wiz 'walk_configured.mjs'), $exe) }; $runs += @{ n = 'setup wizard walks in Edge: next button, leaving, time zone, emergency stop, wording scan'; a = @((Join-Path $wiz 'walk_comfort.mjs'), $exe) } }
    else { Write-Output 'note: Edge not used (not installed or -SkipBrowser); the browser part is skipped.' }
    # The runs are independent (each starts its own host program on a free port with its own settings folder, each browser run
    # its own Edge profile and debugging port), so they run side by side: the longest walk sets the time, not the sum.
    $failed = @()
    $procs = @()
    $idx = 0
    foreach ($r in $runs) {
        $idx++
        $o = Join-Path $OutDir ("run$idx.out")
        $e = Join-Path $OutDir ("run$idx.err")
        $p = Start-Process -FilePath $node.Source -ArgumentList $r.a -NoNewWindow -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
        $null = $p.Handle   # keeps the exit code readable after the process ended
        $procs += @{ r = $r; p = $p; o = $o; e = $e }
    }
    foreach ($x in $procs) {
        $x.p.WaitForExit()
        $code = $x.p.ExitCode
        $out = ((Get-Content -Raw $x.o -ErrorAction SilentlyContinue) + (Get-Content -Raw $x.e -ErrorAction SilentlyContinue))
        $tail = ($out -split "`r?`n" | Where-Object { $_ -match '^(FAIL|PASS|NOTE|test_number_comma|[0-9]+ FAILED|EXCEPTION)' }) -join "`n"
        if ($code -ne 0) { $failed += $x.r.n; Write-Output ("FAIL: " + $x.r.n); Write-Output $tail; Write-Output ($out -split "`r?`n" | Select-Object -Last 15) }
        else { Write-Output ("ok: " + $x.r.n); if ($tail) { Write-Output $tail } }
    }
    $total = [int]((Get-Date) - $t0).TotalSeconds
    Write-Output ("total {0} s (build {1} s)" -f $total, [int]($t1 - $t0).TotalSeconds)
    if ($total -gt 120) { Write-Output 'WARN: over the 2 minute budget.' }
    if ($failed.Count -gt 0) { Write-Output ('FAIL: ' + ($failed -join ', ')); exit 1 }
    Write-Output 'PASS: check_wizard_drive'
    exit 0
} finally {
    Get-Process wizdrive_host -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$OutDir*" } | Stop-Process -Force -ErrorAction SilentlyContinue
    if (-not $PSBoundParameters.ContainsKey('OutDir')) { Remove-Item -Recurse -Force $OutDir -ErrorAction SilentlyContinue }
}
