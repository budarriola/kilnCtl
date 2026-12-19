# checkcache: ok
# check_flash_worker_one_poster.ps1 -- thin wrapper so run_all_checks.ps1's check_*.ps1 glob discovers
# tools/check_flash_worker_one_poster.py (each uart_bridge_ext_post*_on_flash_worker slot has exactly one poster).
$ErrorActionPreference = "Stop"
$pyScript = Join-Path $PSScriptRoot "check_flash_worker_one_poster.py"
if (-not (Test-Path $pyScript)) { throw "check_flash_worker_one_poster.ps1: expected $pyScript not found" }
. (Join-Path $PSScriptRoot "lib_pctools_python.ps1")
$python = Resolve-RealPython
if (-not $python) { throw "no real python 3 found (Store shim rejected); install Python or py launcher" }
& $python $pyScript
$code = $LASTEXITCODE
if ($code -ne 0) { throw "check_flash_worker_one_poster.py exited $code -- see its output above." }
exit 0
