# Holds ONE heavy build-gate slot for the parent's ninja run (build_host_tests.ps1 Invoke-HostNinjaPhase).
# Writes "ok" to -ReadyFile once the slot is held ("no" + exit 3 if it could not be taken within -WaitSec),
# then holds it until -StopFile exists or the parent process exits, and releases it.
param([Parameter(Mandatory)][string]$ReadyFile, [Parameter(Mandatory)][string]$StopFile, [Parameter(Mandatory)][int]$ParentPid,
      [int]$WaitSec = 0, [string]$Label = "kilnfw_host_tests")
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "../../../../tools/build_gate.ps1")
$gate = $null
try {
    $gate = Enter-KilnBuildGate -Label $Label -TimeoutSeconds $(if ($WaitSec -gt 0) { $WaitSec } else { 7200 }) -PollIntervalSeconds 30
} catch {
    Set-Content -LiteralPath $ReadyFile -Value "no"
    exit 3
}
try {
    Set-Content -LiteralPath $ReadyFile -Value "ok"
    while (-not (Test-Path -LiteralPath $StopFile) -and (Get-Process -Id $ParentPid -ErrorAction SilentlyContinue)) { [System.Threading.Thread]::Sleep(300) }
} finally {
    Exit-KilnBuildGate -Gate $gate
}
