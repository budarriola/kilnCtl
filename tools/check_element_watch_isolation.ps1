# checkcache: ok
# check_element_watch_isolation.ps1 -- AGEWATCH hard rule: the element ageing measurement (persist/element_watch*) only measures and reports.
# Nothing in the guards, trips, start refusals, duty, gains or the safety link may read it, so only an allow-list of files may mention it.
#
# WHAT IT CHECKS (text only, comments stripped first so a prose reference never trips it):
#   1. Every .c/.h/.cpp under firmware/KilnFW, firmware/SaftyFW and firmware/CommonFW (test/ directories excluded: tests drive the module) whose CODE
#      names the module (an #include of element_watch*.h, a call or type with the element_watch_/ewf_/ew_ prefix, EW_ST_/EW_ constants) must be on
#      the allow-list below. Anything else fails and is named.
#   2. Every allow-listed file must exist (a rename must not silently empty the list).
#   3. Not vacuous: the module's own files must be seen mentioning it.
#   4. The wiring is there as CALLS, not only as an #include: the once-per-tick feed, the factory reset delete, the delete for a switched kiln (two places) and around a restore.
# ALLOW-LIST (add a later package's reader here and nothing else; AGEFW-2 added the three readers below):
#   persist/element_watch*.c|h            the module
#   persist/telemetry_log.c               calls the feed once per telemetry tick (the only writer)
#   persist/kiln_scope_cfg_files.c        factory reset deletes the file
#   http/dashboard_public_http.c          the "elements" object of GET /api/dashboard_public (read only, every role)
#   http/dashboard_elements_http.c        POST /api/elements/restart ("Measure again"): posts the restart request, reads nothing
#   ui/ui_page_diagnostics.c              the one "Elements" line of the LCD's Relay Life page (read only)
#   ui/ui_page_profile_detail.c           AGEFW-3: the notice line on the LCD's profile page before a start (read only, display only: Start ignores it)
#   persist/kiln_cfg_store.c              a switch to a different kiln calls element_watch_store_erase_for_reset(), its backup's restore set_aside() and settle(): nothing else of the module (checked below)
# Exit 0 PASS, 1 FAIL.
param([string]$RepoRoot)
$ErrorActionPreference = "Stop"
if (-not $RepoRoot) { $RepoRoot = Split-Path -Parent $PSScriptRoot }
$app = Join-Path $RepoRoot "firmware\KilnFW\App\drivers"
$allow = @(
    "persist/telemetry_log.c",
    "persist/kiln_scope_cfg_files.c",
    "http/dashboard_public_http.c",
    "http/dashboard_elements_http.c",
    "ui/ui_page_diagnostics.c",
    "ui/ui_page_profile_detail.c",
    "persist/kiln_cfg_store.c"
)
$allowPrefix = "persist/element_watch"
$pattern = '(?i)(#\s*include\s*["<][^">]*element_watch|\belement_watch_|\bewf_|\bEWF_|\bew_(out|state|rec|hist|band|zone)_t\b|\bEW_(ST|MAX|BANDS|REF|NEED|HIST|MIN|LOSS|ZONE|STEP|IMPROVE|FIG|SWAP|ONE)\w*)'

function Strip-Comments([string]$t) {
    $t = [regex]::Replace($t, '/\*.*?\*/', ' ', 'Singleline')
    return [regex]::Replace($t, '//[^\r\n]*', ' ')
}

try {
    foreach ($a in $allow) {
        if (-not (Test-Path (Join-Path $app $a))) { throw "allow-listed file $a does not exist: update tools/check_element_watch_isolation.ps1" }
    }
    $roots = @("firmware\KilnFW", "firmware\SaftyFW", "firmware\CommonFW") | ForEach-Object { Join-Path $RepoRoot $_ } | Where-Object { Test-Path $_ }
    $bad = @(); $seen = @(); $scanned = 0
    foreach ($r in $roots) {
        $files = Get-ChildItem -Path $r -Recurse -File -Include *.c, *.h, *.cpp -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -notmatch '[\\/](test|tests|build|managed_components|elf_archive)[\\/]' -and $_.FullName -notmatch '[\\/]components[\\/](lvgl|TFT)' }
        foreach ($f in $files) {
            $scanned++
            $txt = Strip-Comments ([System.IO.File]::ReadAllText($f.FullName))
            if ($txt -notmatch $pattern) { continue }
            $rel = $f.FullName.Substring($RepoRoot.Length).TrimStart('\', '/') -replace '\\', '/'
            $inApp = $rel -like "firmware/KilnFW/App/drivers/*"
            $relApp = if ($inApp) { $rel.Substring("firmware/KilnFW/App/drivers/".Length) } else { $rel }
            $seen += $relApp
            $ok = $inApp -and (($allow -contains $relApp) -or $relApp.StartsWith($allowPrefix))
            if (-not $ok) { $bad += $rel }
        }
    }
    if ($scanned -lt 200) { throw "only $scanned source files scanned (expected hundreds): the scan went blind" }
    foreach ($need in @("persist/element_watch.c", "persist/element_watch_feed.c", "persist/telemetry_log.c", "persist/kiln_scope_cfg_files.c", "http/dashboard_public_http.c", "http/dashboard_elements_http.c", "ui/ui_page_diagnostics.c")) {
        if ($seen -notcontains $need) { throw "expected $need to mention the module and it does not: the check is vacuous or the wiring moved" }
    }
    $calls = @(
        @{ File = "persist/telemetry_log.c";        Call = "element_watch_feed_service";          Min = 1 },
        @{ File = "persist/kiln_scope_cfg_files.c"; Call = "element_watch_store_erase_for_reset"; Min = 1 },
        @{ File = "persist/kiln_cfg_store.c";       Call = "element_watch_store_erase_for_reset"; Min = 2 },
        @{ File = "persist/kiln_cfg_store.c";       Call = "element_watch_store_set_aside";       Min = 1 },
        @{ File = "persist/kiln_cfg_store.c";       Call = "element_watch_store_settle";          Min = 1 },
        @{ File = "http/backup_import.c";           Call = "kiln_cfg_store_element_record_settle"; Min = 1 }
    )
    foreach ($c in $calls) {
        $t = Strip-Comments ([System.IO.File]::ReadAllText((Join-Path $app $c.File)))
        $n = [regex]::Matches($t, "\b$($c.Call)\s*\(").Count
        if ($n -lt $c.Min) { throw "$($c.File) calls $($c.Call)() $n time(s), expected at least $($c.Min): the measurement is not wired" }
    }
    # kiln_cfg_store.c may only delete the record (or put its unread copy back): any other name of the module there would be a reader.
    $tc = Strip-Comments ([System.IO.File]::ReadAllText((Join-Path $app "persist/kiln_cfg_store.c")))
    foreach ($m in [regex]::Matches($tc, '(?i)(\belement_watch_\w+|\bew_\w+_t\b|\bEW_\w+)')) {
        if ($m.Value -notin @("element_watch_store_erase_for_reset", "element_watch_store_set_aside", "element_watch_store_settle", "element_watch_store")) { $bad += "persist/kiln_cfg_store.c uses $($m.Value): it may only delete the record or set it aside" }
    }
    if ($bad.Count -gt 0) {
        Write-Host "check_element_watch_isolation FAILED: these files read the element measurement and are not on the allow-list:" -ForegroundColor Red
        $bad | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
        Write-Host "The measurement only measures and reports. Guards, trips, start refusals, duty, gains and the safety link must never read it." -ForegroundColor Red
        exit 1
    }
    Write-Host "check_element_watch_isolation: PASS ($scanned source files scanned, $($seen.Count) mention the module, all on the allow-list)"
    exit 0
} catch {
    Write-Host "check_element_watch_isolation FAILED: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
