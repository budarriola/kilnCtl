# Ninja backend for build_host_tests.ps1 (dot-sourced). Each recorded `cl ...` command line is split into
# (source, flags) pairs; each distinct pair is ONE object edge keyed by a hash of its flags and shared by every
# executable that uses it; /showIncludes + `deps = msvc` give header dependency tracking. build_host_tests.ps1
# remains the single source of the test lists. KILNCTL_HOST_NINJA=0 or no ninja.exe => the old per-exe cl path.

function Find-HostNinja {
    if ($env:KILNCTL_HOST_NINJA -eq '0') { return $null }
    if ($env:KILNCTL_NINJA -and (Test-Path $env:KILNCTL_NINJA)) { return $env:KILNCTL_NINJA }
    $c = Get-Command ninja.exe -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    $idf = Get-ChildItem "C:\Espressif\tools\ninja\*\ninja.exe" -ErrorAction SilentlyContinue | Select-Object -Last 1
    if ($idf) { return $idf.FullName }
    return $null
}

function Get-HostSha1Hex([string]$s) {
    $h = [System.Security.Cryptography.SHA1]::Create().ComputeHash([System.Text.Encoding]::UTF8.GetBytes($s))
    -join ($h | ForEach-Object { $_.ToString("x2") })
}
function ConvertTo-NinjaPath([string]$p) { $p.Replace('$', '$$').Replace(' ', '$ ').Replace(':', '$:') }
function Split-HostCmd([string]$cmd) { [regex]::Matches($cmd, '(?:[^\s"]|"[^"]*")+') | ForEach-Object { $_.Value } }

# Items: objects with Name, Exe, Cmd, (Aux). Writes <OutDir>\build.ninja; returns the items with .Objs / .FullExe added.
# Phony targets: `longpoles` (executables named in LongPoles) and `everything` (all items).
function New-HostNinjaBuild {
    param([string]$OutDir, [string]$Rsp, $Items, [string[]]$LongPoles)
    $OutDir = [System.IO.Path]::GetFullPath($OutDir)
    # the common flags rsp minus /MP (ninja provides the parallelism: one object per edge)
    $nomp = Join-Path $OutDir "host_tests_common_flags_nomp.rsp"
    $rspLines = @(Get-Content -LiteralPath $Rsp | Where-Object { $_ -notmatch '^/MP\d*$' })
    $rspText = ($rspLines -join "`r`n")
    if (-not (Test-Path $nomp) -or ((Get-Content -Raw $nomp) -ne $rspText)) {
        [System.IO.File]::WriteAllText($nomp, $rspText, (New-Object System.Text.UTF8Encoding($false)))
    }
    $rspSig = ($rspLines -join "`n")
    $objs = @{}
    $out = New-Object System.Collections.ArrayList
    foreach ($t in $Items) {
        $tok = @(Split-HostCmd $t.Cmd)
        if ($tok[0] -ne "cl") { throw "unexpected command start: $($tok[0])" }
        $opts = New-Object System.Collections.ArrayList
        $srcs = New-Object System.Collections.ArrayList
        foreach ($x in $tok[1..($tok.Count - 1)]) {
            if ($x -like '@*') {
                $rf = $x.Substring(1).Trim('"')
                if ($rf -like '*host_tests_common_flags.rsp') {
                    # keep its POSITION: options before it (stub /I dirs) win include-order ties
                    [void]$opts.Add('@"' + $nomp + '"')
                } else {
                    foreach ($l in (Get-Content -LiteralPath $rf)) { if ($l.Trim()) { [void]$srcs.Add([System.IO.Path]::GetFullPath($l.Trim().Trim('"'))) } }
                }
                continue
            }
            if ($x -like '/Fo:*' -or $x -like '/Fe:*') { continue }
            if ($x -like '/*') { [void]$opts.Add($x); continue }
            $s = $x.Trim('"')
            if ($s -notmatch '\.c$') { throw "unexpected non-source token '$x' in: $($t.Cmd)" }
            [void]$srcs.Add([System.IO.Path]::GetFullPath($s))
        }
        $fh = (Get-HostSha1Hex ((($opts -join " ") + "`n" + $rspSig))).Substring(0, 12)
        $objList = @()
        foreach ($s in $srcs) {
            $ph = (Get-HostSha1Hex $s.ToLowerInvariant()).Substring(0, 6)
            $o = Join-Path $OutDir ("obj\$fh\" + $ph + "_" + [System.IO.Path]::GetFileNameWithoutExtension($s) + ".obj")
            $objs[$o] = @{ Src = $s; Opts = ($opts -join " ") }
            $objList += $o
        }
        [void]$out.Add([pscustomobject]@{ Name = $t.Name; Exe = $t.Exe; FullExe = [System.IO.Path]::GetFullPath($t.Exe); Objs = $objList; Aux = [bool]$t.Aux })
    }
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.AppendLine("ninja_required_version = 1.7")
    [void]$sb.AppendLine("rule cc")
    [void]$sb.AppendLine("  command = cl /showIncludes `$opts /c /Fo:`"`$out`" `"`$in`"")
    [void]$sb.AppendLine("  deps = msvc")
    [void]$sb.AppendLine("  description = CC `$in")
    [void]$sb.AppendLine("rule link")
    [void]$sb.AppendLine("  command = cl /nologo @`$out.rsp /Fe:`"`$out`"")
    [void]$sb.AppendLine("  rspfile = `$out.rsp")
    [void]$sb.AppendLine("  rspfile_content = `$in_newline")
    [void]$sb.AppendLine("  description = LINK `$out")
    foreach ($o in ($objs.Keys | Sort-Object)) {
        $v = $objs[$o]
        [void]$sb.AppendLine("build $(ConvertTo-NinjaPath $o): cc $(ConvertTo-NinjaPath $v.Src) | $(ConvertTo-NinjaPath $nomp)")
        [void]$sb.AppendLine("  opts = $($v.Opts.Replace('$','$$'))")
    }
    foreach ($e in $out) {
        [void]$sb.AppendLine("build $(ConvertTo-NinjaPath $e.FullExe): link $(($e.Objs | ForEach-Object { ConvertTo-NinjaPath $_ }) -join ' ')")
    }
    $lp = @($out | Where-Object { $LongPoles -contains $_.Name } | ForEach-Object { ConvertTo-NinjaPath $_.FullExe })
    # phony targets keep every ninja command line short (cmd.exe's 8191-char limit)
    if ($lp.Count -gt 0) { [void]$sb.AppendLine("build longpoles: phony $($lp -join ' ')") }
    else { [void]$sb.AppendLine("build longpoles: phony") }
    [void]$sb.AppendLine("build everything: phony $(($out | ForEach-Object { ConvertTo-NinjaPath $_.FullExe }) -join ' ')")
    [void]$sb.AppendLine("default everything")
    $text = $sb.ToString()
    $bn = Join-Path $OutDir "build.ninja"
    if (-not (Test-Path $bn) -or ((Get-Content -Raw $bn) -ne $text)) { [System.IO.File]::WriteAllText($bn, $text, (New-Object System.Text.UTF8Encoding($false))) }
    return $out
}

# ninja output -> lowercase full paths of failed outputs (the path may wrap onto the next line).
function Get-HostNinjaFailedOutputs {
    param([string[]]$Lines)
    $f = @()
    for ($li = 0; $li -lt $Lines.Count; $li++) {
        if ($Lines[$li] -like 'FAILED: *') {
            $r = ($Lines[$li].Substring(8) -replace '^\s*\[code=\d+\]', '').Trim()
            if (-not $r -and ($li + 1) -lt $Lines.Count) { $r = $Lines[$li + 1].Trim() }
            $f += $r.Trim('"').Replace('/', '\').ToLowerInvariant()
        }
    }
    return $f
}
function Test-HostNinjaItemFailed {
    param($Item, [string[]]$FailedOuts)
    if ($FailedOuts -contains $Item.FullExe.ToLowerInvariant()) { return $true }
    foreach ($o in $Item.Objs) { if ($FailedOuts -contains $o.ToLowerInvariant()) { return $true } }
    return (-not (Test-Path -LiteralPath $Item.FullExe))
}

# ninja's `deps = msvc` parses the English "Note: including file:" lines of cl /showIncludes. Probe the real cl
# (vcvars env already imported) and return $null if the prefix matches, else a reason string.
function Test-HostNinjaShowIncludes {
    param([string]$Dir)
    New-Item -ItemType Directory -Force -Path $Dir | Out-Null
    $h = Join-Path $Dir "probe_inc.h"; $c = Join-Path $Dir "probe.c"; $o = Join-Path $Dir "probe.obj"
    Set-Content -LiteralPath $h -Value "int probe_inc_marker;"
    Set-Content -LiteralPath $c -Value "#include `"probe_inc.h`"`nint probe_main(void){return 0;}"
    $txt = (& cmd.exe /c "cl /nologo /showIncludes /c /Fo:`"$o`" `"$c`" 2>&1") -join "`n"
    if ($LASTEXITCODE -ne 0) { return "cl probe failed (exit $LASTEXITCODE)" }
    if ($txt -notmatch '(?m)^Note: including file:\s+.*probe_inc\.h') { return "cl /showIncludes does not print the English 'Note: including file:' prefix (non-English MSVC?)" }
    return $null
}

# After a ninja phase: $true when the run cannot be trusted -- nonzero exit with no parsed FAILED: line, a
# "ninja: error:" line, or no normal ending ("ninja: no work to do" or a final [N/N]). Every item of the phase
# is then a build failure, whatever is on disk.
function Test-HostNinjaPhaseBroken {
    param([string[]]$Lines, $ExitCode, [string[]]$FailedOuts)
    if ($null -eq $ExitCode) { return $true }
    if (@($Lines | Where-Object { $_ -match '^ninja: error:' }).Count -gt 0) { return $true }
    if ($ExitCode -ne 0 -and $FailedOuts.Count -eq 0) { return $true }
    $ended = (@($Lines | Where-Object { $_ -match '^ninja: no work to do' }).Count -gt 0)
    if (-not $ended) {
        foreach ($l in $Lines) { if ($l -match '^\[(\d+)/(\d+)\]' -and $Matches[1] -eq $Matches[2]) { $ended = $true } }
    }
    if (-not $ended -and $ExitCode -eq 0) { return $true }
    return $false
}
