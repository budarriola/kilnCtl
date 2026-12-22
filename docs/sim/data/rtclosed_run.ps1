# rtclosed study runner: one plant file per process. Usage: powershell -File rtclosed_run.ps1 -Exe <sim_realexec.exe> -Plant <R_v_ctot.txt> -Out <csv>
param([string]$Exe, [string]$Plant, [string]$Out, [switch]$Resume, [int[]]$Modes = @(0, 1, 2, 3, 4))
$ErrorActionPreference = "Continue"
$env:RX_FILE = $Plant; $env:RX_FAULT = "open"; $env:RX_QUIET = "1"
$profs = @(
  @{ idx = 15; name = "c6h10"; peak = 1212.79; ats = @(600, 1000, 1150, 1205) },
  @{ idx = 2;  name = "c10h0"; peak = 1285.0;  ats = @(600, 1000, 1220, 1275) })
$plant = [IO.Path]::GetFileNameWithoutExtension($Plant)
$have = @{}
if ($Resume -and (Test-Path $Out)) { Get-Content $Out | Select-Object -Skip 1 | ForEach-Object { $c = $_.Split(","); $have["$($c[1])|$($c[2])|$($c[3])|$($c[4])"] = 1 } }
else { "plant,profile,zone,at_c,mode,end,hours,cone_bot,cone_mid,cone_top,peak_bot,peak_mid,peak_top,dead_over_plan_c,max_over_plan_c,trips,first_trip" | Set-Content -Encoding ascii $Out }
foreach ($p in $profs) { foreach ($z in 0, 1, 2) { foreach ($at in $p.ats) { foreach ($m in $Modes) {
  if ($have.ContainsKey("$($p.name)|$z|$at|$m")) { continue }
  $env:RX_PROF = "$($p.idx)"; $env:RX_FAULT_ZONE = "$z"; $env:RX_FAULT_AT = "$at"
  if ($m -gt 0) { $env:RX_EST = "$m" } else { Remove-Item Env:RX_EST -ErrorAction SilentlyContinue }
  $txt = (& $Exe) -join "`n"
  $res = [regex]::Match($txt, "RESULT .*? hours (\S+) cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+) trips (\d+)")
  $row = [regex]::Match($txt, "finished (\d) faulted (\d)")
  $inj = $txt -match "FAULT injected"
  if (-not $res.Success -or -not $inj) { "$plant,$($p.name),$z,$at,$m,NOINJECT,,,,,,,,,,," | Add-Content -Encoding ascii $Out; continue }
  $pk = @([double]$res.Groups[5].Value, [double]$res.Groups[6].Value, [double]$res.Groups[7].Value)
  $end = if ($row.Groups[1].Value -eq "1") { "done" } elseif ($row.Groups[2].Value -eq "1") { "fault" } else { "capped" }
  $ft = [regex]::Match($txt, "TRIP [^\r\n]*? t=(\d+) s .*? zone (\d) guard (\d+) \(([^)]*)\)[^\r\n]*RUN-FAULT")
  $ftxt = if ($ft.Success) { "t=$($ft.Groups[1].Value) zone $($ft.Groups[2].Value) guard $($ft.Groups[3].Value)" } else { "" }
  $dead = $pk[$z] - $p.peak; $mx = ($pk | Measure-Object -Maximum).Maximum - $p.peak
  "$plant,$($p.name),$z,$at,$m,$end,$($res.Groups[1].Value),$($res.Groups[2].Value),$($res.Groups[3].Value),$($res.Groups[4].Value),$($pk[0]),$($pk[1]),$($pk[2]),$([math]::Round($dead,1)),$([math]::Round($mx,1)),$($res.Groups[8].Value),$ftxt" | Add-Content -Encoding ascii $Out
}}}}
