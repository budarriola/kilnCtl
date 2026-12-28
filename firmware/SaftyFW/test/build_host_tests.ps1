# Builds and runs the host-side unit tests for safety_guards.c with MSVC,
# entirely off-target -- no pico-sdk, no FreeRTOS, no hardware. Mirrors
# firmware/KilnFW/App/test/build_host_tests.ps1's pattern. TODO.md Phase 4.
#
# Usage: powershell -File test\build_host_tests.ps1 [-OutDir <path>]
#
# -OutDir exists because concurrent runs of this script share one build
# directory: the .obj files carry fixed names, so two agents compiling at once
# corrupt each other's objects and produce a link error that looks like a code
# defect. Give each concurrent run its own directory. Mirrors the same
# parameter on KilnFW/App/test/build_host_tests.ps1.
param([string]$OutDir = "", [int]$TestTimeoutSec = 300)
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "../../../tools/host_test_exec.ps1")

$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvarsall.bat not found at $vcvars -- update this path if MSVC Build Tools moved/were reinstalled."
}

$testDir = $PSScriptRoot
$srcDir = Join-Path $testDir "..\src"
$bootDir = Join-Path $testDir "..\bootloader"
$updateDir = Join-Path $testDir "..\src\update"
$commonSrcDir = Join-Path $testDir "..\..\CommonFW\src"
$commonIncDir = Join-Path $testDir "..\..\CommonFW\include"
# TC sheath lag estimator (param 0x010B): the one pure-C module both
# firmwares use, kept with KilnFW's control code.
$tcLagDir = Join-Path $testDir "..\..\KilnFW\App\drivers\control"
# HAL Phase 1a (docs/HW_ABSTRACTION.md) moved uart_owner_tx_policy.c/h
# out of src/tasks/ into firmware/hwAbstraction/pico/uart/ (colocated with
# the rest of the pico UART owner); it is still host-testable on its own
# (no pico-sdk/FreeRTOS dependency), so this script now reaches it there.
$hwAbstractionPicoUartDir = Join-Path $testDir "..\..\hwAbstraction\pico\uart"
# HAL Phase 1b (docs/HW_ABSTRACTION.md "hal_gpio" section): relay_owner.c
# is now a hal_gpio client. hal_gpio.h/hal_status.h live in interface/; the
# host backend under test is fake_gpio.c (host/); relay_owner.c's own host
# build additionally needs a minimal FreeRTOS stub (stubs\freertos_min\) --
# see that directory's FreeRTOS.h for why it exists and its narrow scope.
$hwAbstractionInterfaceDir = Join-Path $testDir "..\..\hwAbstraction\interface"
$hwAbstractionHostDir = Join-Path $testDir "..\..\hwAbstraction\host"
$hwAbstractionCommonDir = Join-Path $testDir "..\..\hwAbstraction\common"
$freertosMinStubDir = Join-Path $testDir "stubs\freertos_min"
# HAL Phase 1b -- max31856.c host build, now a hal_spi client
# (docs/HW_ABSTRACTION.md pico spi_owner adapter). Its only pico-sdk
# dependency left is the raw hardware/gpio.h CS/~FAULT bring-up in
# max31856_init() (outside this migration's scope), stubbed to inert no-ops
# by this dir's hardware/gpio.h -- see that file's own comment.
$hardwareGpioMinStubDir = Join-Path $testDir "stubs\hardware_gpio_min"
# hal_spi_pico.c's OWN adapter-logic host test (test_hal_spi_pico.c) links
# the real hal_spi_pico.c against a small spi_owner stub (spi_owner_stub.c),
# NOT fake_spi.c -- see stubs/spi_owner_stub/spi_owner_stub.h's own comment
# for why this is a different layer than max31856.c's fake_spi-backed test.
$hwAbstractionPicoSpiDir = Join-Path $testDir "..\..\hwAbstraction\pico\spi"
$spiOwnerStubDir = Join-Path $testDir "stubs\spi_owner_stub"

$outDir = if ($OutDir) { $OutDir } else { Join-Path $testDir "build" }
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

. (Join-Path $PSScriptRoot "../../../tools/build_lock.ps1")
. (Join-Path $PSScriptRoot "../../../tools/build_gate.ps1")
$buildLockName = "saftyfw_host_tests_" + ([System.Text.RegularExpressions.Regex]::Replace($outDir, '[^A-Za-z0-9]+', '_'))
# vcvarsall runs ONCE (outside any gate slot); the slot is then taken only around each cl invocation (Invoke-KilnGatedCmd).
Import-KilnVcvarsEnv -Vcvars $vcvars
# Build lock FIRST, with no gate slot held while waiting for it.
$buildLock = Enter-BuildLock -Name $buildLockName
try {
    $exe = Join-Path $outDir "saftyfw_host_tests.exe"

    $sources = @(
        (Join-Path $testDir "test_main.c"),
        (Join-Path $testDir "test_safety_guards.c"),
        (Join-Path $testDir "test_guard_nuisance.c"),
        (Join-Path $testDir "test_debounce_policy.c"),
        (Join-Path $testDir "test_debounce_nuisance.c"),
        (Join-Path $srcDir "debounce_policy.c"),
        (Join-Path $testDir "test_link_frame.c"),
        (Join-Path $testDir "test_link_frame_wire.c"),
        (Join-Path $testDir "test_bootloader_metadata.c"),
        (Join-Path $testDir "test_update.c"),
        (Join-Path $testDir "test_kilnlink_power.c"),
        (Join-Path $testDir "test_tx_watermark.c"),
        (Join-Path $testDir "test_relay_grace.c"),
        (Join-Path $testDir "test_config_store.c"),
        (Join-Path $testDir "test_config_store_ct_channel_fitted.c"),
        (Join-Path $testDir "test_config_store_zone_ct_channel.c"),
        (Join-Path $testDir "test_ct_summed_topology_call_sites.c"),
        (Join-Path $testDir "test_ct_split_map_guards.c"),
        (Join-Path $testDir "test_ct_amps_cal.c"),
        (Join-Path $testDir "test_snapshots.c"),
        (Join-Path $testDir "test_boot_checkin_coverage.c"),
        (Join-Path $testDir "test_watchdog_budget_coverage.c"),
        (Join-Path $testDir "test_watchdog_gate.c"),
        (Join-Path $testDir "test_safety_guards_realistic_trace.c"),
        (Join-Path $srcDir "safety_guards.c"),
        (Join-Path $srcDir "config_store.c"),
        (Join-Path $testDir "fake_log_task.c"),
        (Join-Path $srcDir "config_params.c"),
        (Join-Path $srcDir "ct_amps_cal.c"),
        (Join-Path $srcDir "tasks\link_frame.c"),
        (Join-Path $srcDir "tasks\tx_watermark.c"),
        (Join-Path $srcDir "tasks\relay_grace.c"),
        (Join-Path $srcDir "tasks\watchdog_gate.c"),
        (Join-Path $bootDir "crc32.c"),
        (Join-Path $bootDir "metadata.c"),
        (Join-Path $updateDir "image_header.c"),
        (Join-Path $updateDir "received_ranges.c"),
        (Join-Path $updateDir "update_receiver.c"),
        (Join-Path $updateDir "confirm.c"),
        (Join-Path $commonSrcDir "kilnlink_power.c"),
        (Join-Path $commonSrcDir "kilnlink_frame.c"),
        (Join-Path $commonSrcDir "kilnlink_crc.c"),
        # docs/COMMISSIONING.md section 2 wire family -- config_params.c calls
        # into kilnlink_param_value.c's shared type-tag codec; the frame codecs
        # themselves (set_param/commit_config/get_param/param/get_config_page/
        # config_page/set_log_level) are exercised directly by config_params.c's
        # host tests and by test_link_frame.c's dispatch-id checks.
        (Join-Path $commonSrcDir "kilnlink_param_value.c"),
        (Join-Path $commonSrcDir "kilnlink_set_param.c"),
        (Join-Path $commonSrcDir "kilnlink_commit_config.c"),
        (Join-Path $commonSrcDir "kilnlink_get_param.c"),
        (Join-Path $commonSrcDir "kilnlink_param.c"),
        (Join-Path $commonSrcDir "kilnlink_get_config_page.c"),
        (Join-Path $commonSrcDir "kilnlink_config_page.c"),
        (Join-Path $commonSrcDir "kilnlink_set_log_level.c"),
        (Join-Path $commonSrcDir "kilnlink_commit_config_rejected.c"),
        (Join-Path $commonSrcDir "kilnlink_fw_version.c"), # Frame C drift pin, test_link_frame_wire.c
        (Join-Path $commonSrcDir "kilnlink_inject_tc.c"),
        (Join-Path $testDir "test_kilnlink_inject_tc.c"),
        (Join-Path $hwAbstractionPicoUartDir "uart_owner_tx_policy.c"),
        (Join-Path $testDir "test_uart_owner_tx_policy.c"),
        (Join-Path $srcDir "tasks\clock_health.c"),
        (Join-Path $testDir "test_clock_health.c"),
        (Join-Path $srcDir "tasks\tick_timing.c"),
        (Join-Path $testDir "test_tick_timing.c"),
        (Join-Path $testDir "test_safety_core_stack_budget.c"),
        (Join-Path $testDir "test_safety_core_s8_wiring.c"),
        (Join-Path $testDir "test_safety_core_clear_trip_binding.c"),
        (Join-Path $testDir "test_test_trip.c"),
        (Join-Path $testDir "test_safety_core_polarity_wiring.c"),
        (Join-Path $testDir "test_safety_core_ct_calibration_gate.c"),
        (Join-Path $testDir "test_safety_core_unconfigured_armed_backstop.c"),
        (Join-Path $testDir "test_safety_core_trip_logging.c"),
        (Join-Path $testDir "test_estop_deenergizes_relay.c"),
        (Join-Path $testDir "test_update_task_relay_wiring.c"),
        (Join-Path $testDir "test_reboot_in_place_wiring.c"),
        (Join-Path $srcDir "tasks\tc_type_reapply_policy.c"),
        (Join-Path $srcDir "tasks\sensor_reverify.c"),
        (Join-Path $testDir "test_sensor_reverify.c"),
        (Join-Path $testDir "test_tc_type_reapply_policy.c"),
        (Join-Path $srcDir "tasks\link_task_tc_type_gate.c"),
        (Join-Path $testDir "test_link_task_tc_type_gate.c"),
        (Join-Path $srcDir "tasks\link_task_commit_reject.c"),
        (Join-Path $testDir "test_link_task_commit_reject.c"),
        # SET_PARAM staging as an edit list (KILNLINK_ROBUSTNESS_AUDIT M2/M3).
        (Join-Path $srcDir "tasks\link_staging.c"),
        (Join-Path $testDir "test_link_staging.c"),
        (Join-Path $srcDir "tasks\link_task_announce_eval.c"),
        (Join-Path $testDir "test_link_task_announce_eval.c"),
        (Join-Path $srcDir "tasks\update_task_reboot_policy.c"),
        (Join-Path $commonSrcDir "saftyfw_image_identity.c"),
        (Join-Path $testDir "test_update_task_reboot_policy.c"),
        # 2026-09-18 -- update_task_erase_slot()'s chunk-walk arithmetic, split
        # out of update_task.c (which cannot be host-compiled) so the 64K -> 4K
        # erase-chunk change has a real behavioural test rather than only a
        # source-text scan. See update_task_erase_plan.h.
        (Join-Path $srcDir "tasks\link_rx_drain.c"),
        (Join-Path $testDir "test_link_rx_drain.c"),
        (Join-Path $srcDir "tasks\update_task_erase_plan.c"),
        (Join-Path $testDir "test_update_task_erase_plan.c"),
        # 2026-09-20 -- the vector-table plausibility check behind the new
        # Pico-side slot-linkage validation (owner decision,
        # PICO_AUTO_UPDATE.md): a slot-A-linked image landed in slot B
        # (or vice versa) CRCs correctly but must still be rejected before
        # its slot's metadata is flipped active. See update_task_slot_linkage.h.
        (Join-Path $srcDir "tasks\update_task_slot_linkage.c"),
        (Join-Path $testDir "test_update_task_slot_linkage.c"),
        (Join-Path $testDir "test_update_task_picoupd.c"),
        # 2026-09-21 -- hard refusal to erase/program any flash region
        # overlapping the RUNNING image's own extent (a flat, bootloader-less
        # bench image loaded at XIP_BASE overlapped the metadata sector; see
        # update_task_flash_guard.h).
        (Join-Path $srcDir "tasks\update_task_flash_guard.c"),
        (Join-Path $testDir "test_update_task_flash_guard.c"),
        (Join-Path $srcDir "tasks\update_task_metadata_write.c"),
        (Join-Path $testDir "test_update_task_metadata_write.c"),
        (Join-Path $srcDir "clear_trip_diag_codec.c"),
        (Join-Path $testDir "test_clear_trip_diag_codec.c"),
        (Join-Path $srcDir "watchdog_overdue_diag_codec.c"),
        (Join-Path $testDir "test_watchdog_overdue_diag_codec.c"),
        # HAL Phase 3 item 1 (docs/HW_ABSTRACTION.md "hal_scratch -- pico
        # watchdog-scratch registry"): boot_reason.c/clear_trip_diag.c/
        # watchdog_overdue_diag.c are now hal_scratch.h clients instead of
        # poking watchdog_hw->scratch[] directly, so all three are host-
        # compilable for the first time -- backed here by fake_scratch.c
        # (hwAbstraction/host), the same host hal_scratch.h backend
        # firmware/hwAbstraction/test/test_fake_scratch.c exercises directly.
        # hal_status.c is already linked in below (relay_owner.c's block).
        (Join-Path $srcDir "boot_reason.c"),
        (Join-Path $srcDir "own_ok_persist.c"),
        (Join-Path $srcDir "clear_trip_diag.c"),
        (Join-Path $srcDir "watchdog_overdue_diag.c"),
        (Join-Path $hwAbstractionHostDir "fake_scratch.c"),
        (Join-Path $testDir "test_scratch_migration.c"),
        (Join-Path $testDir "test_log_task_stack_budget.c"),
        (Join-Path $srcDir "max31856_tc_type_policy.c"),
        (Join-Path $testDir "test_max31856_tc_type_policy.c"),
        (Join-Path $srcDir "max31856_decode.c"),
        (Join-Path $testDir "test_max31856_decode.c"),
        (Join-Path $srcDir "max31856_tc_range_policy.c"),
        (Join-Path $testDir "test_max31856_tc_range_policy.c"),
        (Join-Path $srcDir "max31856_fault_pin_policy.c"),
        (Join-Path $testDir "test_max31856_fault_pin_policy.c"),
        (Join-Path $srcDir "max31856_reconfig_retry.c"),
        (Join-Path $testDir "test_max31856_reconfig_retry.c"),
        # 2026-09-23 -- pure poll-count cadence/episode-counting policy for
        # re-checking a VERIFIED part's live CR0/CR1 registers against the
        # shadow max31856.c keeps (a part that resets mid-run and reverts to
        # power-on defaults, undetected by anything else) -- see
        # max31856_live_check.h.
        (Join-Path $srcDir "max31856_live_check.c"),
        (Join-Path $testDir "test_max31856_live_check.c"),
        (Join-Path $srcDir "tasks\thermo_task_drdy_recovery.c"),
        (Join-Path $testDir "test_thermo_task_drdy_recovery.c"),
        (Join-Path $testDir "test_thermo_inject_gate.c"),
        (Join-Path $srcDir "link_diag_flags.c"),
        (Join-Path $testDir "test_link_diag_flags.c"),
        (Join-Path $srcDir "current_presence_policy.c"),
        (Join-Path $testDir "test_current_presence_policy.c"),
        (Join-Path $srcDir "ct_blind_policy.c"),
        (Join-Path $testDir "test_ct_blind_policy.c"),
        (Join-Path $srcDir "discrete_pin_policy.c"),
        (Join-Path $testDir "test_discrete_pin_policy.c"),
        (Join-Path $srcDir "commissioning_gate.c"),
        (Join-Path $testDir "test_commissioning_gate.c"),
        # HAL Phase 1b -- relay_owner.c host build, see the hwAbstraction* dir
        # variables above for the extra /I paths this pulls in.
        (Join-Path $srcDir "tasks\relay_owner.c"),
        (Join-Path $hwAbstractionHostDir "fake_gpio.c"),
        (Join-Path $hwAbstractionCommonDir "hal_status.c"),
        (Join-Path $testDir "test_relay_owner_gpio_init_stubs.c"),
        (Join-Path $testDir "test_relay_owner_gpio_init.c"),
        # HAL Phase 1b -- current_sense.c host build, now a hal_adc client
        # (docs/HW_ABSTRACTION.md "hal_adc -- pico-only"). Only needs the
        # freertos_min stub's xTaskGetTickCount()/portTICK_PERIOD_MS (already
        # pulled in above for relay_owner.c) plus fake_adc.c as its backend --
        # no new stub file, unlike relay_owner.c's task-creation surface.
        (Join-Path $srcDir "current_sense.c"),
        (Join-Path $testDir "test_pico_time_clock.c"), # A2: settable hardware-timer clock for current_sense.c's snapshot stamp
        (Join-Path $hwAbstractionHostDir "fake_adc.c"),
        # current_task.c's current_task_start() is now exercised too (hal_adc_
        # init()/hal_adc_gpio_enable() x3, then xTaskCreate) -- reuses the same
        # xTaskCreate/vTaskCoreAffinitySet/watchdog_task_checkin stubs already
        # defined once in test_relay_owner_gpio_init_stubs.c for relay_owner.c
        # (all TUs link into one executable), so no new stub file is needed.
        # current_task_fn()'s for(;;) loop is never invoked on host, same as
        # relay_owner_task()'s.
        (Join-Path $srcDir "tasks\current_task.c"),
        (Join-Path $testDir "test_current_sense_hal_adc.c"),
        (Join-Path $testDir "test_current_sense_energy.c"),
        # HAL Phase 1b -- max31856.c host build, now a hal_spi client
        # (interface/hal_spi.h, pico backend hal_spi_pico.c). fake_spi.c is the
        # host backend under test; hal_status.c is already linked in above
        # (relay_owner.c's block). max31856_decode.c/max31856_tc_type_policy.c/
        # max31856_tc_range_policy.c/max31856_fault_pin_policy.c are already
        # linked in above for their own standalone host tests.
        (Join-Path $srcDir "max31856.c"),
        (Join-Path $hwAbstractionHostDir "fake_spi.c"),
        (Join-Path $testDir "test_max31856_hal_spi.c")
        # hal_spi_pico.c's own adapter-logic test (test_hal_spi_pico.c) is built
        # as its own SEPARATE executable below, not added here -- it implements
        # the exact same hal_spi_* symbol names fake_spi.c does (both are
        # hal_spi.h backends), so linking both into one exe is an LNK2005
        # multiply-defined-symbol error, not a valid combination.
    )

    # A response file for the cl invocation itself (not just $sources) -- this
    # grew past cmd.exe's ~8191-char command-line limit once the HAL Phase 1b
    # relay_owner.c sources/includes were added ("The command line is too
    # long."), so the compiler args and source list are written to a file and
    # passed as @rsp instead of inline on the cmd.exe command line.
    #
    # /std:c17 -- added for max31856.c's HAL Phase 1b hal_spi.h migration:
    # interface/hal_spi.h is the first header this host build pulls in that uses
    # HAL_ALIGNAS8 (hal_status.h: `_Alignas(8)`, C11), and cl's default C dialect
    # here is pre-C11, so `_Alignas` was an unrecognized identifier -- a real gap
    # in this build's dialect, not something the new source files could work
    # around. hal_flash.h/hal_i2c.h/hal_kv.h/hal_uart.h use the same macro but
    # had no host-test consumer in this build until now, so this was latent
    # rather than already fixed elsewhere. Matches the fuzz build's own
    # /std:c17 below.
    $clMpN = if ($env:KILNCTL_HOST_CL_MP -match '^\d+$' -and [int]$env:KILNCTL_HOST_CL_MP -ge 1) { [int]$env:KILNCTL_HOST_CL_MP } else { [Math]::Max(2, [int][Math]::Floor([Environment]::ProcessorCount / 3)) }
    # /MP: parallel compile of the sources within ONE cl invocation (separate executables still build one at a time, each under its own gate slot). Needs /Fo to be a directory (it is); none of /Gm /Yc /E /EP /P /showIncludes is used here.
    $rspContent = "/nologo /MP$clMpN /W4 /WX /EHsc /std:c17 /I `"$srcDir`" /I `"$srcDir\board`" /I `"$bootDir`" /I `"$updateDir`" /I `"$commonIncDir`" " +
        "/I `"$hwAbstractionInterfaceDir`" /I `"$hwAbstractionHostDir`" /I `"$freertosMinStubDir`" /I `"$hwAbstractionPicoSpiDir`" " +
        "/I `"$hardwareGpioMinStubDir`" " +
        "/I `"$testDir\stubs\pico_time_clock`" " +
        "/I `"$spiOwnerStubDir`" " +
        "/Fo:`"$outDir\obj_main\\`" /Fe:`"$exe`" " +
        (($sources | ForEach-Object { '"' + $_ + '"' }) -join " ")
    $rspPath = Join-Path $outDir "saftyfw_host_tests_cl.rsp"
    Set-Content -Path $rspPath -Value $rspContent -Encoding ascii -NoNewline

    $cmd = "cl @`"$rspPath`""

    # Parallel compile, serial run (mirrors KilnFW/App/test/build_host_tests.ps1).
    # KILNCTL_HOST_BUILD_JOBS (default 4; 1 = serial compiles) bounds concurrent
    # compiles; each is a child process (KilnFW's host_build_worker.ps1) holding
    # ONE heavy gate slot. Every executable has a private obj dir. Test RUNS stay
    # serial and in original order; build output is printed grouped.
    $hostJobs = if ($env:KILNCTL_HOST_BUILD_JOBS -match '^\d+$' -and [int]$env:KILNCTL_HOST_BUILD_JOBS -ge 1) { [int]$env:KILNCTL_HOST_BUILD_JOBS } else { 4 }
    $hostQueue = New-Object System.Collections.ArrayList
    $hostWorker = Join-Path $testDir "..\..\KilnFW\App\test\host_build_worker.ps1"
    $hostPsExe = (Get-Process -Id $PID).Path
    function Add-HostBuild {
        param([string]$Name, [string]$ExePath, [string]$BuildCmd)
        $script:allHostNames += $Name
        $script:queuedBuildCount++
        if (Test-Path $ExePath) { Remove-Item -Force $ExePath }
        $safe = [regex]::Replace($Name, '[^A-Za-z0-9]+', '_')
        $cmdFile = Join-Path $outDir ("job_" + $safe + ".cmd.txt")
        [System.IO.File]::WriteAllText($cmdFile, $BuildCmd)
        [void]$hostQueue.Add([PSCustomObject]@{
            Name = $Name; Exe = $ExePath; CmdFile = $cmdFile; Proc = $null
            OutFile = (Join-Path $outDir ("job_" + $safe + ".out.txt"))
            ErrFile = (Join-Path $outDir ("job_" + $safe + ".err.txt"))
        })
    }
    function Start-HostQueueItems {
        $running = @($hostQueue | Where-Object { $_.Proc -and -not $_.Proc.HasExited }).Count
        foreach ($it in $hostQueue) {
            if ($running -ge $hostJobs) { break }
            if ($it.Proc) { continue }
            $it.Proc = Start-Process -FilePath $hostPsExe -PassThru -WindowStyle Hidden `
                -ArgumentList @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$hostWorker`"", "-CmdFile", "`"$($it.CmdFile)`"", "-Label", "saftyfw_host_tests") `
                -RedirectStandardOutput $it.OutFile -RedirectStandardError $it.ErrFile
            [void]$it.Proc.Handle   # cache handle so ExitCode is readable (PS 5.1 -PassThru quirk)
            $running++
        }
    }
    $exitCodes = @{}
    $global:HostTestTimedOut = @()
    $allHostNames = @()
    $queuedBuildCount = 0
    $buildFailures = @()
    function Complete-HostBuilds {
        Start-HostQueueItems
        foreach ($it in @($hostQueue)) {
            while (-not $it.Proc) { Start-HostQueueItems; if (-not $it.Proc) { Start-Sleep -Milliseconds 200 } }
            while (-not $it.Proc.HasExited) { Start-Sleep -Milliseconds 200; Start-HostQueueItems }
            $it.Proc.WaitForExit()
            $code = $it.Proc.ExitCode
            Write-Host "---- build output: $($it.Name) ----"
            foreach ($f in @($it.OutFile, $it.ErrFile)) {
                if (Test-Path $f) { Get-Content -LiteralPath $f | ForEach-Object { Write-Host $_ } }
            }
            Start-HostQueueItems
            if ($code -ne 0 -or -not (Test-Path $it.Exe)) {
                Write-Host "BUILD FAILED: $($it.Name)"
                $script:buildFailures += $it.Name
                continue
            }
            $script:exitCodes[$it.Name] = Invoke-HostTestProcess -Name $it.Name -ExePath $it.Exe -TimeoutSec $TestTimeoutSec
        }
        $hostQueue.Clear()
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $outDir "obj_main") | Out-Null
    Add-HostBuild -Name "saftyfw_host_tests.exe" -ExePath $exe -BuildCmd $cmd

    # GUARD_TEST_MATRIX.md "Fuzz over every decoder": firmware/CommonFW/test/
    # test_fuzz_payloads.c drives every kilnlink payload decoder (context/
    # status/power/announce/diag/trip/ceiling/clear_trip/set_config/rollback/
    # get_fw_version/set_clock/announce_reboot/set_ct_cal/get_ct_cal/ct_cal/
    # set_log_level/set_param/commit_config/commit_config_rejected/inject_tc/
    # get_param/param/get_config_page/config_page/rollback_result/fw_version) --
    # a separate standalone binary (own `main()`, own deterministic seed/exit
    # code) rather than folded into $sources above, because that file follows
    # CommonFW/test's convention (own executable per ctest target, see
    # firmware/CommonFW/CMakeLists.txt) rather than test_main.c's TEST_CHECK/
    # g_test_count convention, and it needs to link every kilnlink_*.c file --
    # several of which ($sources above only wires the subset the commissioning
    # family actually calls) have no other consumer in this build yet. Built
    # and run as its own step so a fuzz failure is a distinct, clearly-labeled
    # CI failure rather than silently folded into (or invisibly absent from)
    # the $exe check count above.
    # Fail-closed decoder-registration check. test_fuzz_payloads.c's k_cases[]
    # is a hand-maintained list: a payload decoder added to CommonFW and not
    # registered there would silently drop out of fuzz coverage with nothing
    # failing -- "27 decoders fuzzed" would stay printed and stay true, just no
    # longer complete. Enumerate every *_decode symbol declared in the kilnlink
    # headers, subtract the two that are deliberately not in k_cases[], and
    # require the rest to be registered by name.
    #
    #   kilnlink_frame_decode      -- framing layer, fuzzed by CommonFW/test/test_fuzz.c
    #   kilnlink_param_value_decode-- not a payload decoder: (type, in, off, value)
    #                                 with the caller owning the bounds check, so it
    #                                 has no (payload, len, out) contract to fuzz.
    $fuzzSrc = Join-Path $commonSrcDir "..\test\test_fuzz_payloads.c"
    $declared = Get-ChildItem -Path (Join-Path $commonIncDir "kilnlink") -Filter "*.h" |
        Select-String -Pattern "kilnlink_[a-z0-9_]*_decode" -AllMatches |
        ForEach-Object { $_.Matches } | ForEach-Object { $_.Value } | Sort-Object -Unique
    $registered = Select-String -Path $fuzzSrc -Pattern '"(kilnlink_[a-z0-9_]*_decode)"' -AllMatches |
        ForEach-Object { $_.Matches } | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique
    $fuzzExempt = @("kilnlink_frame_decode", "kilnlink_param_value_decode")
    $unregistered = $declared | Where-Object { ($fuzzExempt -notcontains $_) -and ($registered -notcontains $_) }
    if ($unregistered) {
        throw ("kilnlink payload decoder(s) declared but NOT registered in test_fuzz_payloads.c's k_cases[]: " +
            ($unregistered -join ", ") +
            " -- add an adapter + k_cases[] entry (or, if it is genuinely not a (payload,len,out) decoder, " +
            "add it to `$fuzzExempt in this script with the reason).")
    }

    $fuzzExe = Join-Path $outDir "kilnlink_fuzz_payloads.exe"
    $fuzzObjDir = Join-Path $outDir "fuzz_obj"
    New-Item -ItemType Directory -Force -Path $fuzzObjDir | Out-Null
    $fuzzSources = @((Join-Path $commonSrcDir "..\test\test_fuzz_payloads.c")) +
        (Get-ChildItem -Path $commonSrcDir -Filter "kilnlink_*.c" | ForEach-Object { $_.FullName })
    $fuzzSourceArgs = ($fuzzSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $fuzzCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 /I `"$commonIncDir`" " +
        "/Fo:`"$fuzzObjDir\\`" /Fe:`"$fuzzExe`" $fuzzSourceArgs"
    Add-HostBuild -Name "kilnlink_fuzz_payloads.exe" -ExePath $fuzzExe -BuildCmd $fuzzCmd

    # hal_spi_pico.c's own adapter-logic test -- a SEPARATE executable (see
    # this script's earlier comment on why it cannot share test_main.c's exe:
    # it links the real hal_spi_pico.c against spi_owner_stub.c, which defines
    # the same hal_spi_* symbol names fake_spi.c already provides in the main
    # exe above). Own main() (test_hal_spi_pico_main.c), same TEST_CHECK/
    # g_test_count convention as test_main.c, own exit code folded in below.
    $halSpiPicoExe = Join-Path $outDir "hal_spi_pico_tests.exe"
    $halSpiPicoObjDir = Join-Path $outDir "hal_spi_pico_obj"
    New-Item -ItemType Directory -Force -Path $halSpiPicoObjDir | Out-Null
    $halSpiPicoSources = @(
        (Join-Path $testDir "test_hal_spi_pico_main.c"),
        (Join-Path $testDir "test_hal_spi_pico.c"),
        (Join-Path $hwAbstractionPicoSpiDir "hal_spi_pico.c"),
        (Join-Path $spiOwnerStubDir "spi_owner_stub.c")
    )
    $halSpiPicoSourceArgs = ($halSpiPicoSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $halSpiPicoCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 " +
        "/I `"$hwAbstractionInterfaceDir`" /I `"$hwAbstractionPicoSpiDir`" /I `"$spiOwnerStubDir`" " +
        "/I `"$srcDir/board`" /I `"$testDir`" " +
        "/Fo:`"$halSpiPicoObjDir\\`" /Fe:`"$halSpiPicoExe`" $halSpiPicoSourceArgs"
    Add-HostBuild -Name "hal_spi_pico_tests.exe" -ExePath $halSpiPicoExe -BuildCmd $halSpiPicoCmd

    # config_store_flash.c's own host tests (Phase 3 item 2 hal_flash rebase) --
    # a SEPARATE executable for the same reason hal_spi_pico_tests.exe is above:
    # config_store_flash_host_stubs.c defines relay_owner_get_state()/
    # console_uart_puts()/console_uart_write() as bare test doubles, which
    # collide (LNK2005) with the REAL relay_owner.c/console_uart-shaped symbols
    # the main exe links for its own tests. Links the real config_store.c/
    # config_store_flash.c/config_params.c against fake_flash.c (host hal_flash
    # backend) instead of a real RP2040.
    $configStoreFlashHostStubsDir = Join-Path $testDir "stubs\config_store_flash_host_stubs"
    $configStoreFlashExe = Join-Path $outDir "config_store_flash_tests.exe"
    $configStoreFlashObjDir = Join-Path $outDir "config_store_flash_obj"
    New-Item -ItemType Directory -Force -Path $configStoreFlashObjDir | Out-Null
    $configStoreFlashSources = @(
        (Join-Path $testDir "test_config_store_flash.c"),
        (Join-Path $configStoreFlashHostStubsDir "config_store_flash_host_stubs.c"),
        (Join-Path $srcDir "config_store.c"),
        (Join-Path $testDir "fake_log_task.c"),
        (Join-Path $srcDir "config_store_flash.c"),
        (Join-Path $srcDir "config_params.c"),
        # Pure decision -> wire-reason mapping. Linked here as well as into
        # the main exe because test_config_store_flash.c's own MIXED-refusal
        # test (re-review defect 1) drives it with the REAL persisted/cached
        # records this executable's fake_flash backing produces.
        (Join-Path $srcDir "tasks\link_task_commit_reject.c"),
        (Join-Path $bootDir "crc32.c"),
        (Join-Path $commonSrcDir "kilnlink_commit_config_rejected.c"),
        (Join-Path $hwAbstractionHostDir "fake_flash.c"),
        (Join-Path $hwAbstractionCommonDir "hal_status.c")
    )
    $configStoreFlashSourceArgs = ($configStoreFlashSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    # /D SAFTYFW_HOST_TEST_BUILD=1 -- 2026-09-10, opus review finding B: gates
    # config_store_flash.c's two test-only kill switches (s_fallback_test_hook,
    # s_fallback_test_force) so they compile only here, never into the
    # arm-none-eabi target build (CMakeLists.txt does not define this macro).
    # This is the ONLY place that macro is defined in this repo -- see
    # config_store_flash.c's own comment on the #ifdef for what it gates and why.
    $configStoreFlashCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 /D SAFTYFW_HOST_TEST_BUILD=1 " +
        "/I `"$srcDir`" /I `"$srcDir\board`" /I `"$bootDir`" /I `"$commonIncDir`" " +
        "/I `"$hwAbstractionInterfaceDir`" /I `"$hwAbstractionHostDir`" " +
        "/I `"$configStoreFlashHostStubsDir`" /I `"$testDir`" " +
        "/Fo:`"$configStoreFlashObjDir\\`" /Fe:`"$configStoreFlashExe`" $configStoreFlashSourceArgs"
    Add-HostBuild -Name "config_store_flash_tests.exe" -ExePath $configStoreFlashExe -BuildCmd $configStoreFlashCmd

    # Host campaigns 1 and 2 (docs/audits/HOST_TEST_COVERAGE_GAPS_2026-10-09.md).
    # Both are SEPARATE executables: each defines recording fakes for the
    # hardware/link/timer seams (safety_core.c's and link_task.c's callees)
    # that would collide (LNK2005) with the real tasks the main exe links.
    #   safety_core_host_tests.exe -- the REAL safety_core.c + safety_guards.c
    #     driven tick by tick (guards S1..S16: trip, latch, clear, no-false-trip).
    #   link_task_fuzz_tests.exe   -- link_task.c #included, so its RX statics
    #     are reachable; seeded deterministic fuzzer plus targeted frame cases.
    $safetyCoreHostStubsDir = Join-Path $testDir "stubs\safety_core_host"
    $linkTaskHostStubsDir = Join-Path $testDir "stubs\link_task_host"
    $scExe = Join-Path $outDir "safety_core_host_tests.exe"
    $scObjDir = Join-Path $outDir "safety_core_host_obj"
    New-Item -ItemType Directory -Force -Path $scObjDir | Out-Null
    $scSources = @(
        (Join-Path $testDir "test_safety_core_host.c"),
        (Join-Path $srcDir "ct_blind_policy.c"),
        (Join-Path $srcDir "tasks\safety_core.c"),
        (Join-Path $srcDir "safety_guards.c"),
        (Join-Path $srcDir "max31856_tc_range_policy.c"),
        (Join-Path $srcDir "config_store.c"),
        (Join-Path $srcDir "tasks\link_frame.c"),
        (Join-Path $srcDir "tasks\clock_health.c"),
        (Join-Path $srcDir "tasks\tick_timing.c"),
        (Join-Path $srcDir "tasks\reboot_announce.c"),
        (Join-Path $srcDir "tasks\relay_grace.c"),
        (Join-Path $srcDir "tasks\sensor_reverify.c"),
        (Join-Path $srcDir "config_params.c"),
        (Join-Path $bootDir "crc32.c")
    )
    $scSourceArgs = ($scSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $scCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 " +
        "/I `"$srcDir`" /I `"$srcDir\board`" /I `"$srcDir\tasks`" /I `"$srcDir\update`" /I `"$bootDir`" /I `"$commonIncDir`" " +
        "/I `"$hwAbstractionInterfaceDir`" /I `"$hwAbstractionHostDir`" /I `"$hwAbstractionCommonDir`" " +
        "/I `"$freertosMinStubDir`" /I `"$safetyCoreHostStubsDir`" /I `"$testDir`" " +
        "/Fo:`"$scObjDir\\`" /Fe:`"$scExe`" $scSourceArgs"
    Add-HostBuild -Name "safety_core_host_tests.exe" -ExePath $scExe -BuildCmd $scCmd

    $ltExe = Join-Path $outDir "link_task_fuzz_tests.exe"
    $ltObjDir = Join-Path $outDir "link_task_fuzz_obj"
    New-Item -ItemType Directory -Force -Path $ltObjDir | Out-Null
    $ltSources = @(
        (Join-Path $testDir "test_link_task_fuzz.c"),
        (Join-Path $commonSrcDir "saftyfw_image_identity.c"),
        (Join-Path $srcDir "tasks\link_frame.c"),
        (Join-Path $srcDir "tasks\link_rx_drain.c"),
        (Join-Path $srcDir "config_store.c"),
        (Join-Path $srcDir "config_params.c"),
        (Join-Path $bootDir "crc32.c"),
        (Join-Path $srcDir "tasks\link_staging.c"),
        (Join-Path $srcDir "tasks\link_task_announce_eval.c"),
        (Join-Path $srcDir "tasks\link_task_commit_reject.c"),
        (Join-Path $srcDir "tasks\link_task_tc_type_gate.c"),
        (Join-Path $srcDir "tasks\tc_type_reapply_policy.c"),
        (Join-Path $srcDir "tasks\sensor_reverify.c"),
        (Join-Path $srcDir "link_diag_flags.c"),
        (Join-Path $srcDir "tasks\reboot_announce.c"),
        (Join-Path $srcDir "tasks\tick_timing.c")
    ) + @(Get-ChildItem -Path $commonSrcDir -Filter "kilnlink_*.c" | ForEach-Object { $_.FullName })
    $ltSourceArgs = ($ltSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $ltCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 " +
        "/I `"$srcDir`" /I `"$srcDir\board`" /I `"$srcDir\tasks`" /I `"$srcDir\update`" /I `"$bootDir`" /I `"$commonIncDir`" " +
        "/I `"$hwAbstractionInterfaceDir`" /I `"$hwAbstractionHostDir`" /I `"$hwAbstractionCommonDir`" /I `"$hwAbstractionPicoUartDir`" " +
        "/I `"$freertosMinStubDir`" /I `"$linkTaskHostStubsDir`" /I `"$safetyCoreHostStubsDir`" /I `"$testDir`" " +
        "/Fo:`"$ltObjDir\\`" /Fe:`"$ltExe`" $ltSourceArgs"
    Add-HostBuild -Name "link_task_fuzz_tests.exe" -ExePath $ltExe -BuildCmd $ltCmd

    # bootloader/recovery_update.c's own host test -- a SEPARATE executable: it
    # #includes the real recovery_update.c (to reach its static dispatch/status
    # entry points) against bare-metal SDK stubs (stubs\bootloader_sdk_stub:
    # XIP_BASE is a RAM array, flash erase/program have real flash semantics),
    # and defines flash_range_*/uart_*/time_us_64 itself. Links the real
    # persist.c/metadata.c/crc32.c and the pure update decision modules, so the
    # slot-linkage gate and revert paths run the shipped code.
    $blRecoveryStubDir = Join-Path $testDir "stubs\bootloader_sdk_stub"
    $blRecoveryExe = Join-Path $outDir "bootloader_recovery_update_tests.exe"
    $blRecoveryObjDir = Join-Path $outDir "bootloader_recovery_update_obj"
    New-Item -ItemType Directory -Force -Path $blRecoveryObjDir | Out-Null
    $blRecoverySources = @(
        (Join-Path $testDir "test_bootloader_recovery_update_main.c"),
        (Join-Path $testDir "test_bootloader_recovery_update.c"),
        (Join-Path $testDir "test_bootloader_persist.c"),
        (Join-Path $bootDir "persist.c"),
        (Join-Path $bootDir "metadata.c"),
        (Join-Path $bootDir "crc32.c"),
        (Join-Path $updateDir "image_header.c"),
        (Join-Path $updateDir "received_ranges.c"),
        (Join-Path $updateDir "update_receiver.c"),
        (Join-Path $srcDir "tasks\update_task_slot_linkage.c"),
        (Join-Path $commonSrcDir "kilnlink_frame.c"),
        (Join-Path $commonSrcDir "kilnlink_crc.c")
    )
    $blRecoverySourceArgs = ($blRecoverySources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $blRecoveryCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 " +
        "/I `"$blRecoveryStubDir`" /I `"$bootDir`" /I `"$updateDir`" /I `"$srcDir\tasks`" " +
        "/I `"$commonIncDir`" /I `"$testDir`" " +
        "/Fo:`"$blRecoveryObjDir\\`" /Fe:`"$blRecoveryExe`" $blRecoverySourceArgs"
    Add-HostBuild -Name "bootloader_recovery_update_tests.exe" -ExePath $blRecoveryExe -BuildCmd $blRecoveryCmd

    # Campaign 3 -- the REAL thermo_task.c loop, driven through the task
    # harness (stubs\task_harness: captured xTaskCreate, scripted
    # ulTaskNotifyTake/gpio) against max31856.c + fake_spi.c. A SEPARATE exe:
    # the harness defines xTaskCreate/xSemaphore*/gpio_* which the main exe's
    # stubs (freertos_min, hardware_gpio_min) also define. Own main().
    $harnessDir = Join-Path $testDir "stubs\task_harness"
    $thermoTaskExe = Join-Path $outDir "thermo_task_tests.exe"
    $thermoTaskObjDir = Join-Path $outDir "thermo_task_obj"
    New-Item -ItemType Directory -Force -Path $thermoTaskObjDir | Out-Null
    $thermoTaskSources = @(
        (Join-Path $testDir "test_thermo_task_main.c"),
        (Join-Path $testDir "test_thermo_task_faults.c"),
        (Join-Path $testDir "test_thermo_task_stubs.c"),
        (Join-Path $harnessDir "task_harness.c"),
        (Join-Path $srcDir "tasks\thermo_task.c"),
        (Join-Path $srcDir "tasks\sensor_reverify.c"),
        (Join-Path $tcLagDir "tc_lag_comp.c"),
        (Join-Path $srcDir "tasks\thermo_task_drdy_recovery.c"),
        (Join-Path $srcDir "tasks\tick_timing.c"),
        (Join-Path $srcDir "safety_guards.c"),
        (Join-Path $srcDir "max31856.c"),
        (Join-Path $srcDir "max31856_decode.c"),
        (Join-Path $srcDir "max31856_tc_type_policy.c"),
        (Join-Path $srcDir "max31856_tc_range_policy.c"),
        (Join-Path $srcDir "max31856_fault_pin_policy.c"),
        (Join-Path $srcDir "max31856_reconfig_retry.c"),
        (Join-Path $srcDir "max31856_live_check.c"),
        (Join-Path $testDir "fake_log_task.c"),
        (Join-Path $hwAbstractionHostDir "fake_spi.c"),
        (Join-Path $hwAbstractionHostDir "fake_gpio.c"),
        (Join-Path $hwAbstractionHostDir "fake_scratch.c"),
        (Join-Path $hwAbstractionCommonDir "hal_status.c")
    )
    $thermoTaskSourceArgs = ($thermoTaskSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $thermoTaskCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 " +
        "/I `"$harnessDir`" /I `"$srcDir`" /I `"$srcDir\board`" /I `"$srcDir\tasks`" /I `"$bootDir`" /I `"$tcLagDir`" " +
        "/I `"$commonIncDir`" /I `"$hwAbstractionInterfaceDir`" /I `"$hwAbstractionHostDir`" /I `"$testDir\stubs\pico_time_clock`" /I `"$testDir`" " +
        "/Fo:`"$thermoTaskObjDir\\`" /Fe:`"$thermoTaskExe`" $thermoTaskSourceArgs"
    Add-HostBuild -Name "thermo_task_tests.exe" -ExePath $thermoTaskExe -BuildCmd $thermoTaskCmd

    # Campaign 4 -- the REAL watchdog_task.c (deadline table, tick-wrap
    # elapsed, feed withholding, overdue latch, LED) plus the end-to-end
    # "task stops kicking -> hardware watchdog fires" chain via fake_wdt.
    # SEPARATE exe, same reason as thermo_task_tests.exe above. Own main().
    $wdTaskExe = Join-Path $outDir "watchdog_task_tests.exe"
    $wdTaskObjDir = Join-Path $outDir "watchdog_task_obj"
    New-Item -ItemType Directory -Force -Path $wdTaskObjDir | Out-Null
    $wdTaskSources = @(
        (Join-Path $testDir "test_watchdog_task_main.c"),
        (Join-Path $testDir "test_watchdog_task_loop.c"),
        (Join-Path $harnessDir "task_harness.c"),
        (Join-Path $srcDir "tasks\watchdog_task.c"),
        (Join-Path $srcDir "tasks\watchdog_gate.c"),
        (Join-Path $srcDir "watchdog_overdue_diag.c"),
        (Join-Path $srcDir "watchdog_overdue_diag_codec.c"),
        (Join-Path $hwAbstractionHostDir "fake_wdt.c"),
        (Join-Path $hwAbstractionHostDir "fake_gpio.c"),
        (Join-Path $hwAbstractionHostDir "fake_scratch.c"),
        (Join-Path $hwAbstractionCommonDir "hal_status.c")
    )
    $wdTaskSourceArgs = ($wdTaskSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $wdTaskCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 " +
        "/I `"$harnessDir`" /I `"$srcDir`" /I `"$srcDir\board`" /I `"$srcDir\tasks`" /I `"$bootDir`" /I `"$tcLagDir`" " +
        "/I `"$commonIncDir`" /I `"$hwAbstractionInterfaceDir`" /I `"$hwAbstractionHostDir`" /I `"$testDir`" " +
        "/Fo:`"$wdTaskObjDir\\`" /Fe:`"$wdTaskExe`" $wdTaskSourceArgs"
    Add-HostBuild -Name "watchdog_task_tests.exe" -ExePath $wdTaskExe -BuildCmd $wdTaskCmd

    # Round 2 R2-2 -- the REAL discrete_task.c (E-stop S7 / mainFault S6a
    # sampling loop: polarity -> debounce -> published flags -> check-in).
    # SEPARATE exe (task harness must not leak), own main().
    $dtTaskExe = Join-Path $outDir "discrete_task_tests.exe"
    $dtTaskObjDir = Join-Path $outDir "discrete_task_obj"
    New-Item -ItemType Directory -Force -Path $dtTaskObjDir | Out-Null
    $dtTaskSources = @(
        (Join-Path $testDir "test_discrete_task_loop.c"),
        (Join-Path $harnessDir "task_harness.c"),
        (Join-Path $srcDir "tasks\discrete_task.c"),
        (Join-Path $srcDir "discrete_pin_policy.c"),
        (Join-Path $srcDir "debounce_policy.c"),
        (Join-Path $hwAbstractionHostDir "fake_gpio.c"),
        (Join-Path $hwAbstractionCommonDir "hal_status.c")
    )
    $dtTaskSourceArgs = ($dtTaskSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $dtTaskCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 " +
        "/I `"$harnessDir`" /I `"$srcDir`" /I `"$srcDir\board`" /I `"$srcDir\tasks`" /I `"$bootDir`" /I `"$tcLagDir`" " +
        "/I `"$commonIncDir`" /I `"$hwAbstractionInterfaceDir`" /I `"$hwAbstractionHostDir`" /I `"$testDir`" " +
        "/Fo:`"$dtTaskObjDir\\`" /Fe:`"$dtTaskExe`" $dtTaskSourceArgs"
    Add-HostBuild -Name "discrete_task_tests.exe" -ExePath $dtTaskExe -BuildCmd $dtTaskCmd
    # R2-5 (HOST_TEST_COVERAGE_GAPS_ROUND2): the REAL saftyfw_image_identity_record.c
    # (test_link_task_fuzz.c stubs the accessor) round-tripped through the real
    # CommonFW scanner. Own exe: stubs\identity_record_host supplies a fixed
    # saftyfw_build_info.h (commit "0123456789ab", dirty 1).
    $idRecStubDir = Join-Path $testDir "stubs\identity_record_host"
    $idRecExe = Join-Path $outDir "saftyfw_image_identity_record_tests.exe"
    $idRecObjDir = Join-Path $outDir "saftyfw_image_identity_record_obj"
    New-Item -ItemType Directory -Force -Path $idRecObjDir | Out-Null
    $idRecSources = @(
        (Join-Path $testDir "test_saftyfw_image_identity_record.c"),
        (Join-Path $updateDir "saftyfw_image_identity_record.c"),
        (Join-Path $commonSrcDir "saftyfw_image_identity.c")
    )
    $idRecSourceArgs = ($idRecSources | ForEach-Object { '"' + $_ + '"' }) -join " "
    $idRecCmd = "cl /nologo /MP$clMpN /W4 /WX /std:c17 " +
        "/I `"$idRecStubDir`" /I `"$srcDir`" /I `"$srcDir\board`" /I `"$updateDir`" /I `"$bootDir`" /I `"$commonIncDir`" /I `"$hwAbstractionInterfaceDir`" " +
        "/Fo:`"$idRecObjDir\\`" /Fe:`"$idRecExe`" $idRecSourceArgs"
    Add-HostBuild -Name "saftyfw_image_identity_record_tests.exe" -ExePath $idRecExe -BuildCmd $idRecCmd

    Complete-HostBuilds
    if ($buildFailures.Count -gt 0) {
        Write-Host "SAFTYFW HOST TESTS: BUILD FAILED -- $($buildFailures -join ', ')"
        exit 1
    }
    $fuzzExit = $exitCodes["kilnlink_fuzz_payloads.exe"]

    # Each executable above prints its own "all passed"/"ALL PASS" line on
    # success, so whichever one happens to run last leaves that string as the
    # visible console tail even when an EARLIER executable failed -- the exit
    # code below was already correct (first non-zero wins), but the tail read
    # as a pass regardless. Print one explicit aggregate verdict, naming every
    # executable that failed, so the printed tail always matches the exit code.
    # Derived from every Add-HostBuild registration, so a new executable can
    # never be silently ignored. A missing entry (never ran) counts as failure.
    # Fail closed: an empty or short registered list (lost registration) must
    # never read as "all passed".
    $regCount = @($allHostNames).Count
    if ($regCount -eq 0 -or $regCount -ne $queuedBuildCount) {
        Write-Host "SAFTYFW HOST TESTS: FAILED -- registered $regCount executables but queued $queuedBuildCount builds"
        exit 1
    }
    $results = [ordered]@{}
    foreach ($n in $allHostNames) {
        $results[$n] = if ($exitCodes.ContainsKey($n)) { $exitCodes[$n] } else { -1 }
    }
    $failed = $results.GetEnumerator() | Where-Object { $_.Value -ne 0 }
    if ($failed) {
        $names = ($failed | ForEach-Object { if (@($global:HostTestTimedOut) -contains $_.Key) { "$($_.Key) (timed out after $TestTimeoutSec s)" } elseif ($_.Value -eq -1) { "$($_.Key) (did not run)" } else { "$($_.Key) (exit $($_.Value))" } }) -join ", "
        Write-Host "SAFTYFW HOST TESTS: FAILED -- $names"
    } else {
        Write-Host "SAFTYFW HOST TESTS: all passed"
    }

    if ($fuzzExit -ne 0) {
        Write-Host "kilnlink_fuzz_payloads.exe failed: rerun with KILNLINK_FUZZ_SEED=<seed printed above> to reproduce."
    }
    foreach ($e in $results.GetEnumerator()) {
        if ($e.Value -ne 0) { if ($e.Value -lt 0) { exit 1 } else { exit $e.Value } }
    }
    exit 0
} finally {
    Exit-BuildLock -Lock $buildLock
}
