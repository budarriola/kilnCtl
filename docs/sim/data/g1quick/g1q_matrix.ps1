# G1QUICK item 1 / 3a: noisy-frozen thermocouple rows over the plants and gain arms of sim_tube_study (host sim only).
# Usage: powershell -ExecutionPolicy Bypass -File g1q_matrix.ps1 -Exe <sim_tube_study exe> -Out <csv> [-Extra "KILN_G1Q_M=2;KILN_G1Q_MFLOOR=0.25"] [-Rows "02"]
# Plants: 3z-bare (cfg 0), 3z-tube0 (cfg 1), 3z-tubeT (cfg 3), 3z-fixed60 (cfg 4), 1z-bare (cfg 0, KILN_ONEZONE), 1z-tube0 (cfg 1, KILN_ONEZONE).
# Arms: nominal = the plant's own FULL relay result (cfg 1 and 4), else the cfg 1 FULL result (cfg 0 / 3 relays abort on this plant); quick = KILN_G1Q_GAINS=skip (dwell-only, the plant's own); fit = KILN_G1Q_GAINS=fit.
param([string]$Exe, [string]$Out, [string]$Extra = "", [string]$Rows = "02", [string]$Arms = "nominal,skip,fit", [string]$Plants = "3z-bare,3z-tube0,3z-tubeT,3z-fixed60,1z-bare,1z-tube0", [string]$Trace = "")
$ErrorActionPreference = "Stop"
$plantDef = @{
    "3z-bare"    = @{ cfg = 0; one = $false; from = 1 }
    "3z-tube0"   = @{ cfg = 1; one = $false; from = -1 }
    "3z-tubeT"   = @{ cfg = 3; one = $false; from = 1 }
    "3z-fixed60" = @{ cfg = 4; one = $false; from = -1 }
    "1z-bare"    = @{ cfg = 0; one = $true;  from = 1 }
    "1z-tube0"   = @{ cfg = 1; one = $true;  from = -1 }
}
$lines = New-Object System.Collections.ArrayList
[void]$lines.Add("plant,arm,row,ct,guard,time_s,time_hm,true_field_c,gains")
foreach ($p in $Plants.Split(",")) {
    $d = $plantDef[$p]
    foreach ($arm in $Arms.Split(",")) {
        Get-ChildItem Env: | Where-Object { $_.Name -like "KILN_*" } | ForEach-Object { Remove-Item "Env:$($_.Name)" }
        $env:KILN_TUBE_PART = "g1quick"; $env:KILN_G1Q_CFGS = "$($d.cfg)"; $env:KILN_G1Q_ROWS = $Rows
        if ($d.one) { $env:KILN_ONEZONE = "1" }
        if ($arm -eq "nominal") {
            if ($d.from -ge 0) { $env:KILN_TUBE_CFG = "$($d.from),$($d.cfg)"; $env:KILN_G1Q_GAINSFROM = "$($d.from)" } else { $env:KILN_TUBE_CFG = "$($d.cfg)" }
        } else {
            $env:KILN_TUBE_CFG = "$($d.cfg)"; $env:KILN_G1Q_GAINS = $arm
        }
        if ($Extra) { foreach ($kv in $Extra.Split(";")) { $k, $v = $kv.Split("=", 2); Set-Item "Env:$k" $v } }
        if ($Trace) { $env:KILN_G1Q_TRACE = $Trace }
        $txt = & $Exe 2>&1 | Out-String
        $g = ($txt -split "`n" | Where-Object { $_ -like "G1Q gains*" } | Select-Object -First 1)
        $gains = if ($g) { ($g -replace "^G1Q gains [^:]*:", "").Trim().Replace(",", ";") } else { "" }
        $hit = 0
        foreach ($l in ($txt -split "`n")) {
            if ($l -match "G1Q row (.*?) \| (.*?) \| CT (on|off): guard (.+?) at (\d+) s \((\d+):(\d+)\), true field (\d+) C") {
                [void]$lines.Add("$p,$arm,$($Matches[2]),$($Matches[3]),$($Matches[4].Trim()),$($Matches[5]),$($Matches[6]):$($Matches[7]),$($Matches[8]),$gains"); $hit++
            } elseif ($l -match "^\| .*? \| frozen \+0\.3 C noise \| (.*?) \| (on|off) \| NOT DETECTED \|.*? \| (\d+) \|") {
                [void]$lines.Add("$p,$arm,$($Matches[1]),$($Matches[2]),NOT DETECTED,,,$($Matches[3]),$gains"); $hit++
            }
        }
        if ($hit -eq 0) { [void]$lines.Add("$p,$arm,(no rows: no accepted gains or run aborted),,,,,,$gains") }
        if ($Trace) { $txt | Set-Content "$Out.$p.$arm.trace.txt" }
    }
}
$lines | Set-Content $Out -Encoding utf8
$lines | ForEach-Object { $_ }
