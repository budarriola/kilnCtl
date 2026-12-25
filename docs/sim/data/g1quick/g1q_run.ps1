# G1QUICK: run one harness executable with a candidate's env switches and write the log (host sim only).
# Usage: powershell -ExecutionPolicy Bypass -File g1q_run.ps1 -Exe <exe> -Log <file> [-Env "KILN_G1Q_M=1.25;KILN_TUBE_PART=faults"]
param([string]$Exe, [string]$Log, [string]$Env = "")
Get-ChildItem Env: | Where-Object { $_.Name -like "KILN_*" -or $_.Name -like "RX_*" } | ForEach-Object { Remove-Item "Env:$($_.Name)" }
if ($Env) { foreach ($kv in $Env.Split(";")) { $k, $v = $kv.Split("=", 2); Set-Item "Env:$k" $v } }
$sw = [Diagnostics.Stopwatch]::StartNew()
& $Exe | Out-File -Encoding ascii -FilePath $Log
"EXIT $LASTEXITCODE after $([int]$sw.Elapsed.TotalSeconds) s" | Out-File -Append -Encoding ascii -FilePath $Log
