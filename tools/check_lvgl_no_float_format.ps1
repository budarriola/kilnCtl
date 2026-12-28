# checkcache: ok
# check_lvgl_no_float_format.ps1 -- LVGL's own printf (lv_label_set_text_fmt, lv_snprintf, lv_*_fmt) has no float support in this build
# (LV_USE_FLOAT is unset), so a %f/%e/%g given to an lv_ function prints a bare "f" ("Range: f to f" on the number pad).
# Format the number with the C library's snprintf into a buffer and hand LVGL the text.
# Scans every .c under firmware/KilnFW/App/drivers (not test/) and the preview's own LCD sources for a call whose name starts with lv_ and
# ends in _fmt, or is lv_snprintf/lv_vsnprintf/lv_sprintf, and whose statement (up to the closing ";") holds a float conversion.
# Comments are stripped first. Exit 0 pass, 1 violations.
$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$drivers = Join-Path $repoRoot "firmware\KilnFW\App\drivers"
if (-not (Test-Path $drivers)) { throw "check_lvgl_no_float_format: $drivers not found" }

function Remove-CComments([string]$t) {
    $t = [regex]::Replace($t, '/\*.*?\*/', { param($m) ([regex]::Matches($m.Value, "`n") | ForEach-Object { "`n" }) -join '' }, 'Singleline')
    return [regex]::Replace($t, '//[^\r\n]*', '')
}

$callRe = [regex]'\b(lv_[A-Za-z0-9_]*_fmt|lv_snprintf|lv_vsnprintf|lv_sprintf)\s*\('
$floatRe = [regex]'%[-+ #0]*(\*|\d+)?(\.(\*|\d+))?(l|L|h)?[fFeEgGaA]'
$violations = @()
$files = @(Get-ChildItem -Path $drivers -Recurse -File -Filter *.c | Where-Object { $_.FullName -notmatch '\\test\\' })
if ($files.Count -lt 20) { throw "check_lvgl_no_float_format: only $($files.Count) .c files under $drivers -- scan target has gone blind." }
$calls = 0
foreach ($f in $files) {
    $text = Remove-CComments (Get-Content -Raw -Path $f.FullName)
    foreach ($m in $callRe.Matches($text)) {
        $calls++
        $end = $text.IndexOf(';', $m.Index)
        if ($end -lt 0) { continue }
        $stmt = $text.Substring($m.Index, $end - $m.Index)
        if ($floatRe.IsMatch($stmt)) {
            $line = ($text.Substring(0, $m.Index) -split "`n").Count
            $violations += "$($f.FullName.Substring($repoRoot.Length + 1) -replace '\\','/'):${line}: $($m.Groups[1].Value) given a float conversion"
        }
    }
}
if ($calls -eq 0) { throw "check_lvgl_no_float_format: found 0 lv_*_fmt calls -- the pattern has gone blind." }
if ($violations.Count -gt 0) {
    foreach ($v in $violations) { Write-Host "  $v" -ForegroundColor Red }
    throw "$($violations.Count) float conversion(s) given to an LVGL printf: format with snprintf into a buffer first (LV_USE_FLOAT is unset, the output is a bare 'f')."
}
Write-Host "check_lvgl_no_float_format: PASS ($calls lv_ printf-style call(s) in $($files.Count) files, 0 violations)"
exit 0
