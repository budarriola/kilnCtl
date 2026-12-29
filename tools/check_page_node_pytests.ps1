# check_page_node_pytests.ps1 -- the Node-driven web page tests run in the fast check set.
#
# WHY. test_stop_confirmation_pages.py, test_dashboard_pid_popup.py and test_recovery_page_crc.py execute the REAL
# functions of main_page.html / zones_page.html / the recovery page under Node. The full pytest suite takes
# 10+ min and is not part of run_all_checks, so these failed for weeks without anybody looking (a page edit renamed
# helpers; the function extractor choked on a brace inside a string). They finish in about 3 s.
#
# A skip would be a vacuous pass: the tests skip when Node is missing, so this check requires Node, runs with -rs,
# and fails on any skip, on zero tests, and on any failure. No board, no network.
#
# Usage: powershell -ExecutionPolicy Bypass -File tools\check_page_node_pytests.ps1
$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "lib_pctools_python.ps1")

if (-not (Get-Command node -ErrorAction SilentlyContinue)) { throw "check_page_node_pytests: node.exe not found on PATH; the page tests would skip (vacuous pass)" }
$python = Resolve-PcToolsPython -RepoRoot $repoRoot
if (-not $python) { throw "check_page_node_pytests: no python with the PcTools dependencies (pytest) found" }

$tests = @("test_stop_confirmation_pages.py", "test_dashboard_pid_popup.py", "test_recovery_page_crc.py") |
    ForEach-Object { Join-Path $repoRoot "tools\PcTools\tests\$_" }
foreach ($t in $tests) { if (-not (Test-Path -LiteralPath $t)) { throw "check_page_node_pytests: missing $t" } }

$env:PYTHONPATH = Join-Path $repoRoot "tools\PcTools\src"
$out = & $python -m pytest @tests -q --no-header -p no:cacheprovider -p no:xdist -rs -rf 2>&1 | Out-String
$code = $LASTEXITCODE
Write-Host $out
if ($code -ne 0) { throw "check_page_node_pytests: pytest exited $code (a page test failed)" }
if ($out -notmatch '(?m)\b(\d+) passed\b' -or [int]$Matches[1] -lt 1) { throw "check_page_node_pytests: no test passed (vacuous)" }
if ($out -match '(?m)\bskipped\b|^SKIPPED') { throw "check_page_node_pytests: a page test was skipped (Node missing or gated out); a skip proves nothing" }
Write-Host "check_page_node_pytests: OK"
exit 0
