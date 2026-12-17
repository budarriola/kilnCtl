# check_e3q_shift_bounds.ps1 -- E3y MED-5 of docs/AUTOTUNE_ALL_ZONES_PLAN.md: a regeneration of the sim_autotune_e3q acceptance tables may not LOOSEN a bound
# without a coordinator ruling. Compares the working copy of sim_autotune_e3q.c with the committed file at -Base (default origin/main; pass -Base origin/dev to
# compare against the dev tip). What is compared:
#   * k_shift[] (preset, metric, bound, note): a raised bound needs a value-bound ruling in its note; a removed key is a failure unless its preset no longer exists
#     in the file, or it is listed in an "E3Q_REMOVED preset|metric" ledger comment (a resolved gate). A key moved to KNOWN_FAIL keeps its key, so it is compared as a raise.
#   * every numeric "#define E3Q_*" limit (an upper limit that rose; E3Q_COVERED_PRESETS, a floor, that fell), the k_km[] bounds, and the floors of k_exp[]
#     (dwell, gated, fired) and k_exp_ff[] (fired): a loosening needs a value-bound ruling in a comment on the same line, except a floor that fell by no more than the
#     exactly pinned abort column rose (runs that moved from fired to a pinned abort).
# A ruling is the token  RULING:C-YYYY-MM-DD[a-z]@<bound>  (case sensitive, at the start of the note/comment or after white space). The new value must be <= <bound>
# (a floor: >= <bound>), so a later raise past the ruled value fails even with the old token. GEN mode never writes it; "KNOWN_FAIL" notes do not contain it.
# If the file does not exist at -Base (new file there) the comparison is made against the pinned bootstrap commit (the first commit that has it); the pin must
# resolve and hold the file. A -Base that does not resolve, or any git failure other than "path missing", fails closed (exit 2), as does a table that cannot be
# parsed. Exit 0 PASS, 1 FAIL, 2 error.
param([string]$Base = "origin/main", [string]$File = "firmware/KilnFW/App/test/sim_autotune_e3q.c")
$ErrorActionPreference = "Stop"
$Bootstrap = "7a864db40"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..")).Path
Set-Location $repoRoot
$ruleRx = '(^|\s)RULING:C-\d{4}-\d{2}-\d{2}[a-z]?@([0-9]+(?:\.[0-9]+)?)\b'
function Get-Ruling([string]$text) {
    $m = [regex]::Match($text, $ruleRx, 'None')   # case sensitive, anchored on start or white space
    if ($m.Success) { return [double]$m.Groups[2].Value }
    return $null
}
function Read-ShiftTable([string[]]$lines) {
    $txt = ($lines -join "`n")
    $m = [regex]::Match($txt, 'k_shift\[\]\s*=\s*\{(.*?)\{NULL,\s*NULL,\s*0\.0(?:,\s*NULL)?\}', 'Singleline')
    if (-not $m.Success) { throw "k_shift[] table not found" }
    $body = $m.Groups[1].Value
    $opens = [regex]::Matches($body, '\{\s*"').Count
    $h = @{}
    $n = 0
    foreach ($e in [regex]::Matches($body, '\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*([0-9.]+)\s*(?:,\s*(NULL|(?:"(?:[^"\\]|\\.)*"\s*)+))?\s*\}')) {
        $n++
        $note = ""
        if ($e.Groups[4].Success -and $e.Groups[4].Value -ne "NULL") { $note = ([regex]::Matches($e.Groups[4].Value, '"((?:[^"\\]|\\.)*)"') | ForEach-Object { $_.Groups[1].Value }) -join "" }
        $h[$e.Groups[1].Value + "|" + $e.Groups[2].Value] = [pscustomobject]@{ Bound = [double]$e.Groups[3].Value; Note = $note }
    }
    if ($n -ne $opens) { throw "k_shift[]: $opens entries start with a string literal but only $n parsed (an unreadable entry would be skipped silently)" }
    if ($h.Count -eq 0) { throw "k_shift[] table parsed empty" }
    return $h
}
function Read-Defines([string[]]$lines) {
    $h = @{}
    foreach ($l in $lines) {
        $m = [regex]::Match($l, '^\s*#define\s+(E3Q_\w+)\s+([0-9]+(?:\.[0-9]+)?)\b(.*)$')
        if ($m.Success) { $h[$m.Groups[1].Value] = [pscustomobject]@{ Value = [double]$m.Groups[2].Value; Text = $m.Groups[3].Value } }
    }
    return $h
}
# one-line rows between "name[] = {" and the NULL terminator; returns row key -> numbers + the line's text
function Read-Rows([string[]]$lines, [string]$name, [string]$kind) {
    $h = @{}
    $in = $false
    foreach ($l in $lines) {
        if (-not $in) { if ($l -match ([regex]::Escape($name) + '\[\]\s*=\s*\{')) { $in = $true }; continue }
        if ($l -match '^\s*\{NULL') { break }
        if ($kind -eq 'km') {
            foreach ($mm in [regex]::Matches($l, '\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*([0-9.]+)\s*\}')) { $h[$mm.Groups[1].Value + "|" + $mm.Groups[2].Value] = [pscustomobject]@{ N = @([double]$mm.Groups[3].Value); Text = $l } }
        } else {
            $m = [regex]::Match($l, '\{\s*"([^"]+)"\s*,\s*([0-9,\s]+)\}(.*)$')
            if ($m.Success) { $h[$m.Groups[1].Value] = [pscustomobject]@{ N = @($m.Groups[2].Value.Split(',') | ForEach-Object { [double]$_.Trim() }); Text = $m.Groups[3].Value } }
        }
    }
    return $h
}
function Test-Loosen([string]$what, [double]$old, [double]$new, [string]$dir, [string]$text, [double]$abortGain = 0) {
    # dir 'up': a higher value is a loosening (upper limit); 'down': a lower value is (floor)
    $loose = if ($dir -eq 'up') { $new -gt $old + 1e-12 } else { $new -lt $old - 1e-12 }
    if (-not $loose) { return 0 }
    if ($dir -eq 'down' -and ($old - $new) -le $abortGain + 1e-12) { return 0 }   # runs that moved from fired to an exactly pinned abort (the abort column rose by at least as much)
    $r = Get-Ruling $text
    if ($null -ne $r) {
        $ok = if ($dir -eq 'up') { $new -le $r + 1e-12 } else { $new -ge $r - 1e-12 }
        if ($ok) { return 0 }
        Write-Host ("FAIL: {0} loosened {1} -> {2}, beyond its ruled bound {3}" -f $what, $old, $new, $r)
        return 1
    }
    Write-Host ("FAIL: {0} loosened {1} -> {2} without a RULING:C-YYYY-MM-DD[a-z]@<bound> token" -f $what, $old, $new)
    return 1
}
function Get-GitFile([string]$ref, [string]$path) {
    # the lines; $null when the path is missing at a resolving ref; throws on any other git failure
    $ErrorActionPreference = "Continue"
    $err = & git cat-file -e "${ref}:${path}" 2>&1
    $rc = $LASTEXITCODE
    $ErrorActionPreference = "Stop"
    if ($rc -ne 0) {
        if (("$err") -match "does not exist|exists on disk, but not in") { return $null }
        throw "git cat-file ${ref}:${path} failed: $err"
    }
    $ErrorActionPreference = "Continue"
    $raw = & git show "${ref}:${path}" 2>$null
    $rc = $LASTEXITCODE
    $ErrorActionPreference = "Stop"
    if ($rc -ne 0 -or -not $raw) { throw "git show ${ref}:${path} failed" }
    return $raw
}
function Test-Ref([string]$ref) {
    $ErrorActionPreference = "Continue"
    & git rev-parse --verify --quiet "${ref}^{commit}" 2>$null | Out-Null
    $rc = $LASTEXITCODE
    $ErrorActionPreference = "Stop"
    return ($rc -eq 0)
}
try {
    $newLines = Get-Content -LiteralPath (Join-Path $repoRoot $File)
    $newTbl = Read-ShiftTable $newLines
    if (-not (Test-Ref $Base)) { Write-Host "check_e3q_shift_bounds: ERROR base ref $Base does not exist (fail closed)"; exit 2 }
    $baseName = $Base
    $oldRaw = Get-GitFile $Base $File
    if ($null -eq $oldRaw) {
        if (-not (Test-Ref $Bootstrap)) { Write-Host "check_e3q_shift_bounds: ERROR file new at $Base and the bootstrap commit $Bootstrap does not resolve (fail closed)"; exit 2 }
        $oldRaw = Get-GitFile $Bootstrap $File
        if ($null -eq $oldRaw) { Write-Host "check_e3q_shift_bounds: ERROR file missing at $Base and at the bootstrap commit $Bootstrap (fail closed)"; exit 2 }
        Write-Host "check_e3q_shift_bounds: file new at ${Base}: comparing against the bootstrap commit $Bootstrap"
        $baseName = $Bootstrap
    }
    $oldTbl = Read-ShiftTable $oldRaw
} catch { Write-Host "check_e3q_shift_bounds: ERROR $_"; exit 2 }
$bad = 0
$newText = $newLines -join "`n"
$ledger = @{}
foreach ($m in [regex]::Matches($newText, 'E3Q_REMOVED\s+([A-Za-z0-9_@]+\|[A-Za-z0-9_]+)')) { $ledger[$m.Groups[1].Value] = $true }
foreach ($k in $newTbl.Keys) {
    if (-not $oldTbl.ContainsKey($k)) { continue }
    $bad += Test-Loosen ("k_shift $k") $oldTbl[$k].Bound $newTbl[$k].Bound 'up' $newTbl[$k].Note
}
foreach ($k in $oldTbl.Keys) {
    if ($newTbl.ContainsKey($k)) { continue }
    $preset = ($k.Split('|')[0]) -replace '@.*$', ''
    if (-not $newText.Contains('"' + $preset + '"')) { continue }   # the preset is gone
    if ($ledger.ContainsKey($k)) { continue }                       # listed as resolved
    Write-Host ("FAIL: k_shift key {0} was removed (bound {1}); keep it, or list it in an E3Q_REMOVED ledger comment" -f $k, $oldTbl[$k].Bound)
    $bad++
}
$oldDef = Read-Defines $oldRaw
$newDef = Read-Defines $newLines
foreach ($k in $newDef.Keys) {
    if (-not $oldDef.ContainsKey($k)) { continue }
    if ($k -match 'HOLD_S$|^E3Q_(NZ|REASONS|MAX_SEEDS|CT_N)$') { continue }   # not limits
    $dir = if ($k -eq 'E3Q_COVERED_PRESETS') { 'down' } elseif ($k -match '_(GATE|C|S)$|^E3Q_CONE_BAND$') { 'up' } else { $null }
    if ($null -eq $dir) { continue }
    $bad += Test-Loosen ("#define $k") $oldDef[$k].Value $newDef[$k].Value $dir $newDef[$k].Text
}
$oldKm = Read-Rows $oldRaw 'k_km' 'km'
$newKm = Read-Rows $newLines 'k_km' 'km'
foreach ($k in $newKm.Keys) { if ($oldKm.ContainsKey($k)) { $bad += Test-Loosen ("k_km $k") $oldKm[$k].N[0] $newKm[$k].N[0] 'up' $newKm[$k].Text } }
foreach ($k in $oldKm.Keys) { if (-not $newKm.ContainsKey($k)) { Write-Host "FAIL: k_km key $k was removed"; $bad++ } }
foreach ($t in @(@('k_exp', @('dwell', 'gated', 'fired'), 4), @('k_exp_ff', @('fired'), 2))) {
    $o = Read-Rows $oldRaw $t[0] 'row'
    $n = Read-Rows $newLines $t[0] 'row'
    foreach ($k in $o.Keys) {
        if (-not $n.ContainsKey($k)) { if ($newText.Contains('"' + $k + '"')) { Write-Host ("FAIL: {0} row {1} was removed" -f $t[0], $k); $bad++ }; continue }
        for ($i = 0; $i -lt $t[1].Count; $i++) {
            if ($i -ge $o[$k].N.Count -or $i -ge $n[$k].N.Count) { continue }
            $ai = $t[2]
            $gain = 0.0
            if ($ai -lt $o[$k].N.Count -and $ai -lt $n[$k].N.Count) { $gain = $n[$k].N[$ai] - $o[$k].N[$ai] }
            elseif ($ai -lt $n[$k].N.Count) { $gain = $n[$k].N[$ai] }
            $bad += Test-Loosen ("{0} {1} floor {2}" -f $t[0], $k, $t[1][$i]) $o[$k].N[$i] $n[$k].N[$i] 'down' $n[$k].Text $gain
        }
    }
}
Write-Host ("check_e3q_shift_bounds: {0} entries vs {1} at {2}, {3} loosened or removed without a ruling" -f $newTbl.Count, $oldTbl.Count, $baseName, $bad)
if ($bad -gt 0) { exit 1 }
Write-Host "check_e3q_shift_bounds: PASS"
exit 0
