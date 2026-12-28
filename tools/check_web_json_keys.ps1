# check_web_json_keys.ps1 -- thin wrapper so run_all_checks.ps1's check_*.ps1 glob finds tools/check_web_json_keys.py
# (page-read and test-stub JSON names must be names the firmware writes; see that file's header).
# checkcache: ok
$ErrorActionPreference = "Stop"
$pyScript = Join-Path $PSScriptRoot "check_web_json_keys.py"
if (-not (Test-Path $pyScript)) { throw "check_web_json_keys.ps1: expected $pyScript not found" }
. (Join-Path $PSScriptRoot "lib_pctools_python.ps1")
$python = Resolve-RealPython
if (-not $python) { throw "no real python 3 found" }
& $python $pyScript --self-test
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $python $pyScript
exit $LASTEXITCODE
