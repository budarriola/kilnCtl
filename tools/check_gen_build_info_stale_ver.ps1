# check_gen_build_info_stale_ver.ps1 -- M2 (OTA review 2026-12-18): gen_build_info.cmake must FAIL the build when
# the configure-time dev PROJECT_VER (the semver an image declares) does not name HEAD's short hash. A stale
# CMakeCache once produced an image whose semver named an older commit than its FW_GIT_COMMIT.
# Runs the real script with cmake -P against this repo: the semver built from HEAD's own hash must pass; a
# semver naming a different hash must fail with "stale PROJECT_VER". Exit 0 PASS, 1 FAIL, 3 SKIP (no cmake/git).
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$script = Join-Path $root 'firmware/KilnFW/App/drivers/gen_build_info.cmake'
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) { Write-Host 'SKIP: cmake not on PATH'; exit 3 }
$head = (& git -C $root rev-parse --short=7 HEAD).Trim()
if (-not $head) { Write-Host 'SKIP: no git HEAD'; exit 3 }
$other = if ($head.StartsWith('0')) { '1' + $head.Substring(1) } else { '0' + $head.Substring(1) }
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("gbi_" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
function Invoke-Gen([string]$ver) {
    $out = Join-Path $tmp 'build_info.h'
    $args = @("-DOUT=$out", "-DPROJECT_ROOT=$root", "-DTHIS_PROJECT_DIR=$root/firmware/KilnFW", '-DCONFIGURED_RELEASE_VERSION=',
              "-DCONFIGURED_PROJECT_VER=$ver", '-P', $script)
    $env:KILNCTL_RELEASE_VERSION = ''
    $ErrorActionPreference = 'Continue'
    $text = & $cmake @args 2>&1 | Out-String
    $code = $LASTEXITCODE
    return @{ Code = $code; Text = $text }
}
$fail = 0
try {
    foreach ($v in @("v1.0.0-pre.3-5-g$head", "v1.0.0-pre.3-5-g$head-dirty", $head, "$head-dirty")) {
        $r = Invoke-Gen $v
        if ($r.Code -ne 0) { Write-Host "FAIL: '$v' names HEAD $head but gen_build_info failed:`n$($r.Text)"; $fail = 1 }
    }
    foreach ($v in @("v1.0.0-pre.3-5-g$other", "v1.0.0-pre.3-5-g$other-dirty", $other)) {
        $r = Invoke-Gen $v
        if ($r.Code -eq 0 -or $r.Text -notmatch 'stale PROJECT_VER') {
            Write-Host "FAIL: stale '$v' (HEAD $head) was not refused with 'stale PROJECT_VER' (exit $($r.Code))"; $fail = 1
        }
    }
} finally {
    Remove-Item -Recurse -Force -LiteralPath $tmp -ErrorAction SilentlyContinue
}
if ($fail) { exit 1 }
Write-Host "PASS: gen_build_info.cmake accepts a PROJECT_VER naming HEAD ($head) and refuses a stale one"
exit 0
