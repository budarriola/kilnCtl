# check_schedule_held_parity.ps1 -- E3z-F3: production (profile_executor.c) and the firing-eval sim (sim_firing_eval.c)
# must derive "the schedule is held this tick" from the one helper exec_schedule_held_for() (profile_executor_internal.h),
# so the sim's held-tick set cannot drift from the executor's. Exit 0 = pass, 1 = fail.
param([string]$Root = (Join-Path $PSScriptRoot '..'))
$ErrorActionPreference = 'Stop'
$fail = 0
function Fail($m) { Write-Host "check_schedule_held_parity: FAIL $m"; $script:fail = 1 }
$hdr  = Get-Content -Raw (Join-Path $Root 'drivers/control/profile_executor_internal.h')
$prod = Get-Content -Raw (Join-Path $Root 'drivers/control/profile_executor.c')
$sfe  = Get-Content -Raw (Join-Path $Root 'test/sim_firing_eval.c')
$m = [regex]::Match($hdr, 'static inline bool exec_schedule_held_for\(bool autotune_run, bool arrival_waiting\)\s*\{\s*return !autotune_run && arrival_waiting;\s*\}')
if (-not $m.Success) { Fail 'helper definition missing or changed in profile_executor_internal.h' }
# (file, text, autotune-flag argument, expected helper-call count, arrival-wait argument)
foreach ($f in @(@('profile_executor.c', $prod, 's_exec.at_run', 1, 'arrival_waiting_this_tick'), @('sim_firing_eval.c', $sfe, 'adapt_on', 1, 'g_tick_info.valid && g_tick_info.arrival_waiting'))) {
    $assign = [regex]::Matches($f[1], 's_exec\.schedule_held\s*=[^;]*;')
    if ($assign.Count -ne 1) { Fail "$($f[0]): expected exactly one s_exec.schedule_held assignment, found $($assign.Count)"; continue }
    $text = $assign[0].Value
    $calls = [regex]::Matches($text, 'exec_schedule_held_for\(([^,]*),')
    if ($calls.Count -ne $f[3]) { Fail "$($f[0]): expected $($f[3]) exec_schedule_held_for call(s) in the assignment, found $($calls.Count): $text" }
    foreach ($c in $calls) { if ($c.Groups[1].Value.Trim() -ne $f[2]) { Fail "$($f[0]): autotune_run argument must be $($f[2]), found $($c.Groups[1].Value.Trim())" } }
    # the second argument (the arrival-wait signal) is pinned too: a different signal would hold the schedule on other ticks
    $a2 = [regex]::Match($text, 'exec_schedule_held_for\([^,]*,\s*(.*)\)\s*;')
    if (-not $a2.Success -or $a2.Groups[1].Value.Trim() -ne $f[4]) { Fail "$($f[0]): arrival_waiting argument must be exactly '$($f[4])', found '$($a2.Groups[1].Value.Trim())'" }
    if ($text -match '\?') { Fail "$($f[0]): the assignment must not be a conditional expression: $text" }
    # the assignment must be a plain statement: nothing before it on its line, and the previous code line must not be a brace-less if/else/for/while
    $pre = $f[1].Substring(0, $assign[0].Index)
    $lineStart = $pre.LastIndexOf("`n") + 1
    if ($pre.Substring($lineStart).Trim() -ne '') { Fail "$($f[0]): the s_exec.schedule_held assignment shares its line with other code: '$($pre.Substring($lineStart).Trim())'" }
    $prevLines = @($pre.Substring(0, $lineStart).Split("`n") | ForEach-Object { $_.Trim() } | Where-Object { $_ -ne '' -and $_ -notmatch '^(//|/\*|\*)' })
    if ($prevLines.Count -gt 0 -and $prevLines[-1] -match '^(\}\s*)?(if|else|for|while)\b[^;{}]*$') { Fail "$($f[0]): the s_exec.schedule_held assignment is the body of a brace-less conditional/loop: '$($prevLines[-1])'" }
    if ($text -match 'ramp_lock') { Fail "$($f[0]): the ramp lock must never hold the schedule (E3z-F3: freezing there starved the lagging zone), found: $text" }
    # whatever is left once the helper calls are removed must not contain its own boolean logic
    $rest = [regex]::Replace($text, 'exec_schedule_held_for\([^)]*\)', 'H')
    if ($rest -match '\|\||&&|!') { Fail "$($f[0]): the assignment carries its own boolean logic outside the helper: $text" }
}
# E3z-F3: no other write to schedule_held anywhere in drivers/control or test (the unrelated terminal-state clear in profile_executor_relay_io.c, `s_exec.schedule_held = false;`, is the only allowed extra)
$allowed = @{ 'profile_executor.c' = 1; 'sim_firing_eval.c' = 1; 'profile_executor_relay_io.c' = 1 }
foreach ($d in @('drivers/control', 'test')) {
    foreach ($file in Get-ChildItem -Path (Join-Path $Root $d) -Recurse -Include *.c, *.h) {
        $t = Get-Content -Raw $file.FullName
        $w = [regex]::Matches($t, '\bschedule_held\s*=(?!=)[^;]*;')
        if ($w.Count -eq 0) { continue }
        if ($file.Name -eq 'profile_executor_relay_io.c') {
            foreach ($x in $w) { if ($x.Value -notmatch '^schedule_held\s*=\s*false\s*;$') { Fail "$($file.Name): unexpected schedule_held write: $($x.Value)" } }
        } elseif (-not $allowed.ContainsKey($file.Name) -or $w.Count -ne 1) { Fail "$($file.Name): unexpected schedule_held write(s): $($w.Count)" }
    }
}
# E3z-F3: the freeze floor rate: one helper reading the zone guard config; both consumers must pass it as the last pid_update_terms_ex argument.
$pidTick = Get-Content -Raw (Join-Path $Root 'drivers/control/profile_executor_pid_tick.c')
if ($hdr -notmatch 'exec_hold_freeze_min_rate_c_per_min\(const zone_runtime_t \*z\)\s*\{\s*return thermal_guard_climb_floor_rate_c_per_min\(&z->guard_cfg\);\s*\}') { Fail 'exec_hold_freeze_min_rate_c_per_min must return thermal_guard_climb_floor_rate_c_per_min(&z->guard_cfg)' }
foreach ($f in @(@('profile_executor_pid_tick.c', $pidTick), @('sim_firing_eval.c', $sfe))) {
    $c = [regex]::Matches($f[1], 'pid_update_terms_ex\([^;]*;')
    if ($c.Count -ne 1) { Fail "$($f[0]): expected exactly one pid_update_terms_ex call, found $($c.Count)"; continue }
    if ($c[0].Value -notmatch ',\s*s_exec\.schedule_held,\s*exec_hold_freeze_min_rate_c_per_min\(z\)\);$') { Fail "$($f[0]): pid_update_terms_ex must end with s_exec.schedule_held, exec_hold_freeze_min_rate_c_per_min(z): $($c[0].Value)" }
}
if ($fail -eq 0) { Write-Host 'check_schedule_held_parity: PASS' }
exit $fail
