param([string]$Exe, [string]$Out, [string]$EnvList = "")
foreach ($kv in $EnvList.Split(';')) { if ($kv) { $i = $kv.IndexOf('='); Set-Item -Path ("Env:" + $kv.Substring(0, $i)) -Value $kv.Substring($i + 1) } }
$t = Get-Date
& $Exe 2>&1 | Out-File -Encoding ascii -FilePath $Out
"EXITED $LASTEXITCODE after $([int]((Get-Date) - $t).TotalSeconds) s" | Out-File -Append -Encoding ascii -FilePath $Out
