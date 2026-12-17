# check_e3q_shift_bounds.ps1 -- E3y MED-5 of docs/AUTOTUNE_ALL_ZONES_PLAN.md: a regeneration of the sim_autotune_e3q k_shift[] table may not RAISE an existing
# bound. Diffs the table in the working copy against the committed table at -Base (default origin/main, the promoted baseline; pass -Base origin/dev to compare
# against the dev tip). A raised bound passes only when its note contains a coordinator ruling token "RULING:<id>"; GEN mode never writes that token and a
# KNOWN_FAIL note does not contain it. New entries (no match at -Base) are findings, not raises. A file that does not exist at a resolving base is all-new (nothing to raise): PASS. Fails closed: a base ref that does not resolve, a table missing in the working copy, an entry the
# parser cannot read (every "{" followed by a string literal must parse), or a table that parses empty is an error (exit 2). Exit 0 PASS, 1 FAIL, 2 error.
# Entry forms read: {"p","m",1.0}  {"p","m",1.0,NULL}  {"p","m",1.0,"note"}  {"p","m",1.0,"note part 1" "note part 2"} (adjacent literals are concatenated).
param([string]$Base = "origin/main", [string]$File = "firmware/KilnFW/App/test/sim_autotune_e3q.c")
$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..")).Path
Set-Location $repoRoot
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
try {
    $newTbl = Read-ShiftTable (Get-Content -LiteralPath (Join-Path $repoRoot $File))
    & git rev-parse --verify --quiet "${Base}^{commit}" 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) { Write-Host "check_e3q_shift_bounds: ERROR base ref $Base does not exist (fail closed)"; exit 2 }
    $ErrorActionPreference = "Continue"
    $oldRaw = & git show "${Base}:${File}" 2>$null
    $ErrorActionPreference = "Stop"
    if ($LASTEXITCODE -ne 0 -or -not $oldRaw) { Write-Host "check_e3q_shift_bounds: file new at ${Base}: nothing to compare"; Write-Host "check_e3q_shift_bounds: PASS"; exit 0 }
    $oldTbl = Read-ShiftTable $oldRaw
} catch { Write-Host "check_e3q_shift_bounds: ERROR $_"; exit 2 }
$bad = 0
foreach ($k in $newTbl.Keys) {
    if (-not $oldTbl.ContainsKey($k)) { continue }
    if ($newTbl[$k].Bound -gt $oldTbl[$k].Bound + 1e-12 -and $newTbl[$k].Note -notmatch 'RULING:\S+') {
        Write-Host ("FAIL: k_shift {0} raised {1} -> {2} without a RULING:<id> note (note: '{3}')" -f $k, $oldTbl[$k].Bound, $newTbl[$k].Bound, $newTbl[$k].Note)
        $bad++
    }
}
Write-Host ("check_e3q_shift_bounds: {0} entries vs {1} at {2}, {3} raised without a ruling" -f $newTbl.Count, $oldTbl.Count, $Base, $bad)
if ($bad -gt 0) { exit 1 }
Write-Host "check_e3q_shift_bounds: PASS"
exit 0
