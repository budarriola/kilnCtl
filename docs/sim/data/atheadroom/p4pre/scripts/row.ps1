param([string]$Exe, [string]$Bracket, [string]$Ct = "on", [string]$Level = "1222.2", [string]$Tag, [string]$Extra = "", [string]$OutDir = "C:\wt\atp4pre_scratch\out")
# one ownerkiln autotune row (the envs of docs/sim/data/ownerkiln/ownerkiln_rows.py), foreground
$envs = @{ KILN_OWNERKILN_BRACKET = $Bracket; KILN_TUBE_PART = "ownerreal"; KILN_OWNERREAL_VARIANTS = "3"; KILN_TUBE_REAL_STOP = "1"; KILN_G1AT_ATONLY = "1"; KILN_TUBE_KILNMAX = "1355" }
if ($Level -ne "default") { $envs.KILN_TUBE_TTEST = $Level }
if ($Ct -eq "on") { $envs.KILN_TUBE_CT = "1"; $envs.KILN_ATHIGH_RELIEF = "1" }
foreach ($kv in $Extra.Split(';')) { if ($kv) { $i = $kv.IndexOf('='); $envs[$kv.Substring(0, $i)] = $kv.Substring($i + 1) } }
$saved = @{}
foreach ($k in $envs.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); Set-Item -Path "Env:$k" -Value $envs[$k] }
$out = Join-Path $OutDir "$Tag.txt"
$t = Get-Date
& $Exe 2>&1 | Out-File -Encoding ascii -FilePath $out
foreach ($k in $envs.Keys) { if ($null -eq $saved[$k]) { Remove-Item "Env:$k" -ErrorAction SilentlyContinue } else { Set-Item -Path "Env:$k" -Value $saved[$k] } }
"$Tag done in $([int]((Get-Date) - $t).TotalSeconds) s, exit $LASTEXITCODE"
Select-String -Path $out -Pattern '^autotune: state|^HRC FIRE' | ForEach-Object { $_.Line.Trim() }
