# Holds ONE heavy build-gate slot for the parent's ninja run (build_host_tests.ps1 Invoke-HostNinjaPhase).
# Writes "ok" to -ReadyFile once the slot is held ("no" + exit 3 if it could not be taken within -WaitSec, or the
# parent died while waiting), then holds it until -StopFile exists or the parent process exits, and releases it.
# -WaitSec 0 = wait as long as the gate takes (checked in 5 s slices, so a dead parent is noticed).
# Known limit: the gate watchdog only sees compilers that are DESCENDANTS of the holder; ninja is the parent's child, so a
# phase past KILNCTL_BUILD_GATE_MAX_HOLD_SEC (2700 s) would count as idle. Phases take minutes; see CHECKS.md.
param([Parameter(Mandatory)][string]$ReadyFile, [Parameter(Mandatory)][string]$StopFile, [Parameter(Mandatory)][int]$ParentPid,
      [int]$WaitSec = 0, [string]$Label = "kilnfw_host_tests")
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "../../../../tools/build_gate.ps1")
$gate = $null
$deadline = if ($WaitSec -gt 0) { [DateTime]::UtcNow.AddSeconds($WaitSec) } else { [DateTime]::UtcNow.AddSeconds(7200) }
while ($null -eq $gate) {
    if (-not (Get-Process -Id $ParentPid -ErrorAction SilentlyContinue) -or [DateTime]::UtcNow -ge $deadline) { Set-Content -LiteralPath $ReadyFile -Value "no"; exit 3 }
    try {
        $gate = Enter-KilnBuildGate -Label $Label -TimeoutSeconds $(if ($WaitSec -gt 0) { [Math]::Max(1, $WaitSec) } else { 5 }) -PollIntervalSeconds 30
    } catch {
        $gate = $null
        if ($WaitSec -gt 0) { Set-Content -LiteralPath $ReadyFile -Value "no"; exit 3 }
    }
}
try {
    Set-Content -LiteralPath $ReadyFile -Value "ok"
    while (-not (Test-Path -LiteralPath $StopFile) -and (Get-Process -Id $ParentPid -ErrorAction SilentlyContinue)) { [System.Threading.Thread]::Sleep(300) }
} finally {
    Exit-KilnBuildGate -Gate $gate
}
