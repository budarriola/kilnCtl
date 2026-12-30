# Exit 1 when the LCD program is missing or older than any source it is built from (the firmware's drivers folder, the preview's own LCD sources), else 0.
# Used by start_preview.cmd so that after a project update the LCD picture shows the new code. Reads only file dates.
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$exe = Join-Path $here "build\lcd_preview.exe"
if (-not (Test-Path $exe)) { exit 1 }
$t = (Get-Item $exe).LastWriteTimeUtc
$roots = @((Join-Path $here "..\..\..\firmware\KilnFW\App\drivers"), (Join-Path $here "..\..\..\firmware\hwAbstraction"), $here)
foreach ($r in $roots) {
    if (-not (Test-Path $r)) { continue }
    $new = Get-ChildItem -Path $r -Recurse -File -Include *.c, *.h, *.txt, *.ps1 -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch '\\build\\' -and $_.LastWriteTimeUtc -gt $t } | Select-Object -First 1
    if ($new) { exit 1 }
}
exit 0
