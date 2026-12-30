param([string]$Exe,[string]$Preset,[string]$Gains,[string]$Out,[string]$Extra="")
Get-ChildItem Env: | Where-Object { $_.Name -like "KILN_*" } | ForEach-Object { Remove-Item "Env:$($_.Name)" }
$env:KILN_TUBE_PART="g1quick"; $env:KILN_G1Q_CFGS="0"; $env:KILN_G1Q_ROWS="02"; $env:KILN_TUBE_CFG="0"; $env:KILN_G1Q_PRESET=$Preset
if($Gains){$env:KILN_G1Q_GAINS=$Gains}
if($Extra){foreach($kv in $Extra.Split(";")){$k,$v=$kv.Split("=",2);Set-Item "Env:$k" $v}}
& $Exe 2>&1 | Out-File -Encoding ascii $Out
