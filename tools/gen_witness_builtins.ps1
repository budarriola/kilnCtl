# Regenerates docs/WITNESS_CONE_BUILTINS.md from the BUILTIN_ROW lines of the witness host test.
# Usage: powershell -ExecutionPolicy Bypass -File tools\gen_witness_builtins.ps1
# Builds and runs the main host test executable (-Only kilnctl_host_tests.exe) and takes the rows from its output.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $env:TEMP ('witness_builtins_' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $out | Out-Null
try {
    & (Join-Path $root 'firmware\KilnFW\App\test\build_host_tests.ps1') -OutDir $out -Only 'kilnctl_host_tests\.exe' *> (Join-Path $out 'build.log')
    # The host build script runs the executable it builds; its output (UTF-16 log) carries the rows.
    $lines = Get-Content (Join-Path $out 'build.log') | Where-Object { $_ -match 'BUILTIN_ROW\|' }
    if (-not $lines) { throw 'no BUILTIN_ROW lines printed' }
    $md = @('# Builtin profiles: rated cone vs computed witness firing cone', '',
        "Pure data for the owner (docs/WITNESS_CONE_PLAN.md sec 3.4, 9.1). The computed cone is the witness firing cone: the cone whose heat-work forecast F at the end of the planned schedule is closest to 1 (dT 0, no trims, from 20 C, rising rate-0 segments climbing at 60 C/hr). The rated cone is the catalogue's own ``.cone`` field, which the witness ignores. Peak = the highest-target segment: its target, the ramp rate that reaches it (0 = no limit) and its hold.",
        '', 'Regenerate with ``tools/gen_witness_builtins.ps1`` (runs the host test and takes its ``BUILTIN_ROW`` lines).', '',
        '| Code | Rated cone | Computed firing cone | Peak C | Peak ramp C/hr | Peak hold min |', '|---|---|---|---|---|---|')
    $match = 0; $tot = 0
    foreach ($l in $lines) {
        $f = ($l.Trim() -replace '^BUILTIN_ROW\|', '').Split('|')
        $md += "| $($f[0]) | $($f[1]) | $($f[2]) | $($f[3]) | $($f[4]) | $($f[5]) |"
        if ($f[1] -ne 'Unrated') { $tot++; if ($f[1] -eq $f[2]) { $match++ } }
    }
    $md += ''; $md += "$match of $tot rated entries equal the computed cone. The others differ by a cone or two; entries marked Unrated carry no cone in the catalogue."
    $md += ''; $md += '## Known problem (owner 2026-12-14)'; $md += ''
    $md += '9 of the 18 rated builtins did not match their computed cone (e.g. BQ1000 is cone 06 on Orton''s chart, not 05). Names are left as they are for now, and the witness feature ignores them. Five of the nine were `5HALF` computed cones; since half cones are never the firing cone (decision 45) they now compute as the whole cone and 14 of 18 match.'
    Set-Content -Path (Join-Path $root 'docs\WITNESS_CONE_BUILTINS.md') -Value $md -Encoding utf8
} finally { Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue }
