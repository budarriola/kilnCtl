# Start the read-only kiln run logger detached, output redirected into the run folder.
# Prints the PID and the folder. Stop it with:  Stop-Process -Id <PID>
# Host comes from -KilnHost or the environment variable KILNCTL_KILN_HOST (never stored in a file).
# Credentials come from KILNCTL_WEB_USERNAME / KILNCTL_WEB_PASSWORD (User scope), never from arguments.
# See docs/KILN_RUN_LOGGER.md.
param(
    [string]$KilnHost = $env:KILNCTL_KILN_HOST,
    [double]$Period = 10,
    [double]$MaxHours = 24,
    [string]$Out = '',
    [switch]$Once
)
$ErrorActionPreference = 'Stop'
if (-not $KilnHost) { throw 'give -KilnHost or set KILNCTL_KILN_HOST' }
$pcTools = Split-Path -Parent $PSScriptRoot
$repo = Split-Path -Parent (Split-Path -Parent $pcTools)
if (-not $Out) { $Out = Join-Path $repo ('logs\kilnrun_' + (Get-Date -Format 'yyyyMMdd_HHmmss')) }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
foreach ($n in 'KILNCTL_WEB_USERNAME', 'KILNCTL_WEB_PASSWORD') {
    if (-not [Environment]::GetEnvironmentVariable($n)) {
        $v = [Environment]::GetEnvironmentVariable($n, 'User')
        if ($v) { Set-Item -Path "Env:$n" -Value $v }
    }
}
$a = @('run', '--project', $pcTools, 'python', '-m', 'kilnctrl.kiln_run_logger', '--host', $KilnHost,
       '--period', "$Period", '--max-hours', "$MaxHours", '--out', $Out)
if ($Once) { $a += '--once' }
$p = Start-Process -FilePath 'uv' -ArgumentList $a -WorkingDirectory $pcTools -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $Out 'console.out') -RedirectStandardError (Join-Path $Out 'console.err')
"PID: $($p.Id)"
"FOLDER: $Out"
