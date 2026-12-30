# check_saftyfw_s7_cap_wiring.ps1 -- source scan: SAFTYFW_IMAGE_CAP_S7_PERSIST (saftyfw_image_identity_record.c) is only
# honest while the S7 restore path exists. Pins (1) main.c calls safety_core_restore_estop_latch() (guarded by
# boot_reason_estop_latched_at_reboot) BEFORE vTaskStartScheduler(), (2) boot_reason.c's scratch layout (regs 0/1, 'SAFT'
# magic) and boot_reason.h's REBOOT_LATCHED_FLAG 0x100, (3) update_task.c marks the deliberate reboot, (4) the v3 record
# really sets the bit. A change to any of these needs a new capability bit, not a silent edit.
$ErrorActionPreference = "Stop"
$saftyDir = Resolve-Path (Join-Path $PSScriptRoot "..")
function Fail([string]$m) { Write-Host "FAILED: $m" -ForegroundColor Red; exit 1 }
function StripComments([string]$t) { ($t -replace '(?s)/\*.*?\*/', '') -replace '(?m)//.*$', '' }
$main = StripComments (Get-Content -Raw (Join-Path $saftyDir "src\main.c"))
$restore = [regex]::Match($main, 'boot_reason_estop_latched_at_reboot\s*\([^)]*\)\s*\)\s*\{\s*safety_core_restore_estop_latch\s*\(\s*\)\s*;')
if (-not $restore.Success) { Fail "main.c does not call safety_core_restore_estop_latch() under boot_reason_estop_latched_at_reboot()" }
$sched = $main.IndexOf('vTaskStartScheduler(')
if ($sched -lt 0) { Fail "main.c has no vTaskStartScheduler() call" }
if ($restore.Index -ge $sched) { Fail "main.c restores the S7 latch AFTER vTaskStartScheduler()" }
$br = StripComments (Get-Content -Raw (Join-Path $saftyDir "src\boot_reason.c"))
if ($br -notmatch '#define\s+SAFTYFW_TRIP_REASON_SCRATCH\s+0\b') { Fail "boot_reason.c trip-reason scratch register is not 0" }
if ($br -notmatch '#define\s+SAFTYFW_TRIP_MAGIC_SCRATCH\s+1\b') { Fail "boot_reason.c magic scratch register is not 1" }
if ($br -notmatch '#define\s+SAFTYFW_TRIP_MAGIC_WORD\s+0x53414654u') { Fail "boot_reason.c magic word is not 0x53414654u ('SAFT')" }
if ($br -notmatch 'void\s+boot_reason_mark_deliberate_reboot\s*\(') { Fail "boot_reason.c lost boot_reason_mark_deliberate_reboot()" }
$brh = StripComments (Get-Content -Raw (Join-Path $saftyDir "src\boot_reason.h"))
if ($brh -notmatch '#define\s+BOOT_REASON_REBOOT_LATCHED_FLAG\s+0x100u') { Fail "boot_reason.h BOOT_REASON_REBOOT_LATCHED_FLAG is not 0x100u" }
$ut = Get-Content -Raw (Join-Path $saftyDir "src\tasks\update_task.c") # no comment stripping: the file holds string literals
if ($ut -notmatch '(?m)^[ \t]*boot_reason_mark_deliberate_reboot\s*\(') { Fail "update_task.c no longer marks the deliberate reboot" }
$rec = StripComments (Get-Content -Raw (Join-Path $saftyDir "src\update\saftyfw_image_identity_record.c"))
if ($rec -notmatch '\.capability_flags\s*=\s*SAFTYFW_IMAGE_CAP_S7_PERSIST\s*,') { Fail "the v3 identity record does not set SAFTYFW_IMAGE_CAP_S7_PERSIST" }
Write-Host "PASS: S7_PERSIST capability is tied to the S7 restore path (main.c order, scratch layout, deliberate-reboot mark)" -ForegroundColor Green
exit 0
