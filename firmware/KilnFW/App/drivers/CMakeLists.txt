# The simulated-plant backend and the thermal model it drives are only
# compiled into a KILNCTL_SIM_PLANT build. sim_plant.c deliberately lives in
# App/test/ and is shared with the host test binary rather than copied here --
# one model, so a guard trip on the host means the same thing on the board.
set(SIM_SRCS "")
if(CONFIG_KILNCTL_SIM_PLANT)
    set(SIM_SRCS "sim/sim_backend.c" "../test/sim_plant.c")
endif()

# TODO.md 10.6a: pre-gzip the embedded web pages (+ theme.css) so
# esp_http_server can serve the compressed body straight from flash with a
# Content-Encoding: gzip header -- no runtime compression cost, smaller flash
# usage, faster transfer for any client sending Accept-Encoding: gzip (every
# real browser does; the corresponding *_http.c handlers check the header
# defensively before relying on that -- see TODO.md 10.6a's status note).
#
# zones_page.html is included here too (2026-08-21): it was the one holdout,
# left raw because its handler lives in zones_http.c, owned by parallel work
# at the time this list was first built. That work is done; zones_http.c's
# page_get_handler now serves the gzip body via web_client_accepts_gzip()/
# web_send_gzip_not_acceptable(), same as every other *_http.c handler in
# this file's list, off the renamed _binary_zones_page_html_gz_start/_end
# symbols.
#
# execute_process (configure-time), not add_custom_command (build-time):
# idf_component_register's EMBED_TXTFILES list below is evaluated as soon as
# CMake reaches that call, so the .gz files must already exist on disk by
# then -- a build-time custom command's COMMAND wouldn't have run yet at
# that point. set_property(... CMAKE_CONFIGURE_DEPENDS ...) below makes
# editing any one of these source files force a CMake reconfigure (and so a
# re-gzip) on the next build, so this doesn't silently embed a stale
# compressed blob after a source edit the way a one-shot configure-time step
# alone would.
#
# Windows dev-machine compatibility (this project is developed on Windows,
# per README.md): find_package(Python3) + a one-line `python -c` gzip
# invocation avoids depending on a Unix `gzip` binary being on PATH, which
# this project's dev machines cannot assume.
# CMAKE_BUILD_EARLY_EXPANSION guard: ESP-IDF's build system re-includes every
# component's CMakeLists.txt in a stripped-down early pass just to harvest
# REQUIRES/PRIV_REQUIRES (component_get_requirements.cmake sets this variable
# true for that pass only -- see esp-idf/tools/cmake/scripts/
# component_get_requirements.cmake). Discovered the hard way, 2026-08-18: with
# no guard, the execute_process() gzip calls below ran during THAT early pass
# too, where CMAKE_CURRENT_SOURCE_DIR does not yet point at this directory --
# every gzip call failed with "FileNotFoundError" reading a nonexistent
# App/drivers/build/<page>.html. Top-level code in a component's CMakeLists.txt
# always runs twice for this reason; anything with a real side effect (a file
# write, a subprocess, anything not just declaring SRCS/REQUIRES) has to check
# this guard or it silently runs in a context where its own path assumptions
# are wrong.
get_filename_component(KILNCTL_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    set(KILNCTL_GZIP_ASSETS
        "net/wifi_provision_page.html" "http/main_page.html"
        "http/profiles_page.html" "http/readiness_page.html" "http/theme.css"
        "net/ota_page.html" "http/nav.js" "http/app.js"
        "http/diagnostics_page.html" "http/safety_page.html"
        "http/settings_page.html" "http/backup_page.html"
        "http/settings_display_page.html"
        "http/rates_page.html"
        "http/safety_commissioning_page.html"
        "http/safety_config_page.html"
        "http/zones_page.html"
        "http/setup_wizard_page.html"
        "http/kiln_configs_page.html"
        "http/commissioning_shared.js"
        "http/login_page.html" "net/security_page.html"
        "http/live_profile_page.html")
    set(KILNCTL_GZIP_ASSET_FILES "")
    foreach(asset ${KILNCTL_GZIP_ASSETS})
        get_filename_component(kilnctl_gz_basename "${asset}" NAME)
        set(kilnctl_gz_src "${CMAKE_CURRENT_SOURCE_DIR}/${asset}")
        set(kilnctl_gz_out "${CMAKE_CURRENT_BINARY_DIR}/${kilnctl_gz_basename}.gz")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" -c
                "import gzip, shutil, sys; shutil.copyfileobj(open(sys.argv[1], 'rb'), gzip.open(sys.argv[2], 'wb', 9))"
                "${kilnctl_gz_src}" "${kilnctl_gz_out}"
            RESULT_VARIABLE KILNCTL_GZIP_RESULT
        )
        if(NOT KILNCTL_GZIP_RESULT EQUAL 0)
            message(FATAL_ERROR "App/drivers/CMakeLists.txt: failed to gzip ${asset} for EMBED_TXTFILES")
        endif()
        list(APPEND KILNCTL_GZIP_ASSET_FILES "${kilnctl_gz_out}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${kilnctl_gz_src}")
    endforeach()
endif()

# Owner decision 2026-09-20 (docs/PICO_AUTO_UPDATE.md, overriding its
# own sec 2 "CORRECTION 2026-09-18"): embed both SaftyFW two-slot bootloader
# images directly into this application build -- see
# net/pico_image_embedded.h's own doc comment for the full rationale and the
# fleet-wide-refusal hazard this creates. Produced by
# firmware/SaftyFW/test/check_00_saftyfw_target_build.ps1 (which links
# SaftyFW_slotA.elf/SaftyFW_slotB.elf) followed by
# `arm-none-eabi-objcopy -O binary <slot>.elf <slot>.bin` for each slot --
# this component does not build SaftyFW itself, it only refuses to configure
# if the two .bin files are not already sitting in firmware/SaftyFW/build/.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    set(KILNCTL_SAFTYFW_SLOTA_BIN "${KILNCTL_REPO_ROOT}/firmware/SaftyFW/build/SaftyFW_slotA.bin")
    set(KILNCTL_SAFTYFW_SLOTB_BIN "${KILNCTL_REPO_ROOT}/firmware/SaftyFW/build/SaftyFW_slotB.bin")
    if(NOT EXISTS "${KILNCTL_SAFTYFW_SLOTA_BIN}")
        message(FATAL_ERROR "App/drivers/CMakeLists.txt: missing ${KILNCTL_SAFTYFW_SLOTA_BIN} -- "
                             "run firmware/SaftyFW/test/check_00_saftyfw_target_build.ps1, then "
                             "arm-none-eabi-objcopy -O binary firmware/SaftyFW/build/SaftyFW_slotA.elf "
                             "${KILNCTL_SAFTYFW_SLOTA_BIN}")
    endif()
    if(NOT EXISTS "${KILNCTL_SAFTYFW_SLOTB_BIN}")
        message(FATAL_ERROR "App/drivers/CMakeLists.txt: missing ${KILNCTL_SAFTYFW_SLOTB_BIN} -- "
                             "run firmware/SaftyFW/test/check_00_saftyfw_target_build.ps1, then "
                             "arm-none-eabi-objcopy -O binary firmware/SaftyFW/build/SaftyFW_slotB.elf "
                             "${KILNCTL_SAFTYFW_SLOTB_BIN}")
    endif()
    # Refuse to embed a bench-only SaftyFW image (SAFTYFW_THERMO_ASSUME_DRDY,
    # SAFTYFW_HONOR_SIM_PLANT, SAFTYFW_ENABLE_USB_STDIO). The check runs at BUILD
    # time (add_custom_command below), not at configure time: the SaftyFW header is
    # rewritten every SaftyFW build, so a configure dependency on it forced a CMake
    # re-run on every KilnFW build.
    set(KILNCTL_SAFTYFW_BUILD_INFO "${KILNCTL_REPO_ROOT}/firmware/SaftyFW/build/saftyfw_build_info.h")
    set(KILNCTL_SAFTYFW_REFUSE_CMAKE "${KILNCTL_REPO_ROOT}/firmware/SaftyFW/tools/refuse_bench_only_image.cmake")
    include("${KILNCTL_SAFTYFW_REFUSE_CMAKE}")
    set(KILNCTL_SAFTYFW_BENCH_STAMP "${CMAKE_CURRENT_BINARY_DIR}/saftyfw_bench_guard.stamp")
    add_custom_command(OUTPUT "${KILNCTL_SAFTYFW_BENCH_STAMP}"
        COMMAND ${CMAKE_COMMAND}
            "-DCHECK_HEADER=${KILNCTL_SAFTYFW_BUILD_INFO}"
            "-DCHECK_BINS=${KILNCTL_SAFTYFW_SLOTA_BIN}|${KILNCTL_SAFTYFW_SLOTB_BIN}"
            "-DSTAMP=${KILNCTL_SAFTYFW_BENCH_STAMP}"
            -P "${KILNCTL_SAFTYFW_REFUSE_CMAKE}"
        DEPENDS "${KILNCTL_SAFTYFW_BUILD_INFO}" "${KILNCTL_SAFTYFW_SLOTA_BIN}"
                "${KILNCTL_SAFTYFW_SLOTB_BIN}" "${KILNCTL_SAFTYFW_REFUSE_CMAKE}"
        COMMENT "bench-only guard: scanning SaftyFW header and slot bins"
        VERBATIM)
    add_custom_target(saftyfw_bench_guard DEPENDS "${KILNCTL_SAFTYFW_BENCH_STAMP}")
endif()

# esp_driver_tsens (driver/temperature_sensor.h, used by board_temps.c for
# the ESP32-S3 internal die-temperature sensor) is named on the assumption
# that this IDF version keeps the same per-peripheral esp_driver_* component
# split as esp_driver_i2c/esp_driver_spi/etc. above -- NOT confirmed against
# an installed IDF v6.0.2 tree from inside this repo (no managed_components/
# manifest or installed SDK checkout was reachable to grep). If the build
# reports this component unknown, check
# $IDF_PATH/components/esp_driver_tsens (or wherever temperature_sensor.h
# actually lives in the installed toolchain) and fix the name here.
idf_component_register(SRCS "hw/MAX31856.c"
                       "hw/max31856_codec.c"
                       "hw/SX1509.c"
                       "owners/kiln_io.c"
                       "owners/kiln_io_owner.c"
                       "owners/thermo_owner.c"
                       "hw/panel_spi.c"
                       "hw/panel_spi_bringup.c"
                       "hw/panel_spi_draw.c"
                       "hw/panel_spi_blit.c"
                       "hw/panel_codec.c"
                       "hw/st7796_panel.c"
                       "hw/panel_detect.c"
                       "ui/lvgl_port.c"
                       "ui/kiln_ui.c"
                       "ui/ui_page_home.c"
                       "ui/ui_page_home_actions.c"
                       "ui/ui_page_home_chart.c"
                       "ui/ui_page_home_refresh.c"
                       "ui/ui_page_home_cool.c"
                       "ui/ui_page_home_live.c"
                       "ui/ui_page_home_graph.c"
                       "ui/ui_page_home_rail.c"
                       "ui/ui_unit_entry.c"
                       "ui/ui_profile_builder_segment_logic.c"
                       "ui/ui_page_edit_firing.c"
                       "ui/ui_page_live_decide.c"
                       "ui/ui_profile_list_order.c"
                       "ui/ui_page_safety.c"
                       "ui/ui_page_safety_logic.c"
                       "ui/ui_page_network_secret.c"
                       "ui/ui_page_config.c"
                       "ui/ui_page_temperature.c"
                       "ui/ui_page_temperature_safety.c"
                       "ui/ui_page_network.c"
                       "ui/ui_page_network_manage.c"
                       "ui/lvgl_mem_psram.c"
                       "ui/ui_page_diagnostics.c"
                       "ui/ui_page_touch_cal.c"
                       "ui/ui_page_touch_test.c"
                       "ui/ui_page_profiles.c"
                       "ui/ui_page_profile_picker.c"
                       "ui/ui_page_profile_picker_format.c"
                       "ui/ui_page_profile_detail.c"
                       "ui/ui_page_profile_segments.c"
                       "ui/ui_page_profile_builder_zones.c"
                       "ui/ui_page_profile_builder_segment.c"
                       "ui/ui_page_profile_builder_review.c"
                       "ui/ui_confirm.c"
                       "ui/ui_num_pad.c"
                       "ui/lcd_auth_state.c"
                       "ui/ui_lcd_keypad.c"
                       "ui/ui_lcd_lock.c"
                       "ui/ui_worker.c"
                       "ui/lcd_credential_bridge.c"
                       "persist/touch_cal_store.c"
                       "persist/setup_wizard_progress.c"
                       "persist/unit_pref.c"
                       "control/ramp_assist_cfg.c"
                       "ui/ui_theme.c"
                       "ui/ui_topbar.c"
                       "ui/wifi_status_ui.c"
                       "hw/NS2009.c"
                       "hw/touch_dev.c"
                       # FT6336U.c: FT6336U capacitive touch controller driver
                       # for the not-yet-connected MSP4031 module -- see its
                       # own header comment. Compiled in (so it stays buildable
                       # and its unvalidated register logic stays host-testable
                       # via touch_dev.c's pure mapping split) but never
                       # instantiated anywhere: dead code at runtime on every
                       # board that exists today, which is still the NS2009.
                       "hw/FT6336U.c"
                       "ui/screen_idle.c"
                       "hw/backlight_pwm.c"
                       "persist/display_power_policy.c"
                       "persist/display_power_cfg.c"
                       "persist/aux_outputs_cfg.c"
                       "persist/energy_rates.c"
                       "persist/energy_rates_cfg.c"
                       "persist/cooling_cfg.c"
                       "persist/ct_verify_store.c"
                       "persist/witness_offsets_store.c"
                       "persist/tc_suspect_store.c"
                       "persist/witness_run_store.c"
                       "safety/safety_link.c"
                       "safety/safety_link_frame.c"
                       "safety/safety_link_frames.c"
                       "safety/heat_owner_active_decide.c"
                       "safety/s2_cool_floor.c"
                       "safety/safety_link_inbox.c"
                       "safety/safety_link_poll.c"
                       "safety/safety_link_commands.c"
                       "safety/safety_link_payload.c"
                       "safety/safety_trip_decision.c"
                       "hw/i2c_scan.c"
                       "bridge/uart_log_bridge.c"
                       "bridge/link_watchdog_decide.c"
                       "bridge/uart_bridge.c"
                       "bridge/uart_bridge_thermo.c"
                       "bridge/uart_bridge_io.c"
                       "bridge/uart_bridge_touch.c"
                       "bridge/uart_bridge_ui_test.c"
                       "bridge/uart_bridge_safety.c"
                       "bridge/uart_bridge_system.c"
                       "bridge/uart_bridge_info.c"
                       "bridge/uart_bridge_ext.c"
                       "bridge/uart_bridge_ext_control.c"
                       "bridge/uart_bridge_ext_autotune.c"
                       "bridge/uart_bridge_ext_wifi.c"
                       "persist/telemetry_format.c"
                       "persist/telemetry_log.c"
                       "persist/run_energy.c"
                       "persist/run_energy_feed.c"
                       "persist/element_watch.c"
                       "persist/element_watch_state.c"
                       "persist/element_watch_store.c"
                       "persist/element_watch_feed.c"
                       "persist/element_watch_feed_gather.c"
                       "persist/element_watch_text.c"
                       "persist/telemetry_time_sync.c"
                       "persist/event_log.c"
                       "persist/event_log_emit.c"
                       "persist/log_store.c"
                       "persist/log_store_mount.c"
                       "persist/cfg_fs.c"
                       "persist/cfg_fs_format_gate.c"
                       "persist/cfg_fs_mount.c"
                       "persist/flash_worker_wait.c"
                       "persist/cfg_fs_status.c"
                       "persist/cfgfs_file_validate.c"
                       "persist/pref_cfg_fs.c"
                       "persist/cfg_save_barrier.c"
                       "persist/dualwrite_window.c"
                       "http/dualwrite_window_http.c"
                       "http/log_http.c"
                       "http/live_edit_apply.c"
                       "owners/relay_authority.c"
                       "persist/relay_cycles.c"
                       "control/run_state.c"
                       "persist/boot_guard.c"
                       "persist/pico_update_attempts.c"
                       # docs/PICO_AUTO_UPDATE.md G1 -- the persisted
                       # description of whatever SaftyFW image is staged in
                       # the pico_img partition, which is what turns a staged
                       # image into a re-usable boot-time update source. See
                       # its header for why the plan's "embed the image in
                       # the ESP build" shape is not implementable here.
                       "persist/pico_image_manifest.c"
                       "safety/danger_mode.c"
                       "safety/watchdog_cfg.c"
                       "safety/rtc_watchdog.c"
                       "safety/crash_report.c"
                       "safety/estop_verification.c"
                       "safety/readiness_gate.c"
                       "safety/ct_leak_alarm.c"
                       "control/ct_leak_alarm_service.c"
                       "safety/system_mode_gate.c"
                       "safety/safety_cfg_writer_guard.c"
                       "persist/nvs_report.c"
                       "http/factory_reset.c"
                       "http/sw_reset_http.c"
                       "http/cfg_fs_format_http.c"
                       "http/dashboard_http.c"
                       # dashboard_http.c split 2026-09-04 (ROADMAP.md M15,
                       # the 1500-line rule) -- see
                       # dashboard_http_internal.h's own doc comment for the
                       # file map.
                       "http/dashboard_status_http.c"
                       "http/dashboard_settings_http.c"
                       "http/dashboard_elements_http.c"
                       "http/aux_outputs_http.c"
                       "http/energy_rates_http.c"
                       "http/run_energy_http.c"
                       "http/aux_outputs_http_core.c"
                       "http/zone_aux_convert_http.c"
                       "http/zone_aux_convert_core.c"
                       "http/dashboard_exec_http.c"
                       "http/firing_trace_http.c"
                       "http/dashboard_autotune_http.c"
                       "http/dashboard_public_http.c"
                       "http/dashboard_json.c"
                       "http/diagnostics_http.c"
                       "http/partition_info_http.c"
                       "http/diag_bundle.c"
                       "http/diag_bundle_http.c"
                       "http/settings_http.c"
                       "net/time_sync.c"
                       "net/time_sync_tz.c"
                       "net/pico_auto_update_state.c"
                       # docs/PICO_AUTO_UPDATE.md G1/G2/G3: the staged
                       # image's verified description and self-declared build
                       # identity, and the one-shot boot task that compares it
                       # against what the Pico reports and acts on the answer.
                       "net/pico_image_source.c"
                       "net/pico_auto_update_boot.c"
                       # Owner decision 2026-09-20: embedded SaftyFW slot
                       # images (see the EMBED_FILES block below and
                       # pico_image_embedded.h's own doc comment) and the
                       # erase/write/manifest sequence shared with
                       # http/ota_http_pico.c's upload path.
                       "net/pico_image_embedded.c"
                       "net/pico_img_stage.c"
                       "http/backup_http.c"
                       "persist/backup_json.c"
                       "http/backup_export.c"
                       "http/backup_import.c"
                       # backup_http.c split 2026-09-04 (ROADMAP.md M15's
                       # 1500-line item) -- see backup_http_internal.h's own
                       # doc comment for the file map.
                       # docs/GITHUB_RELEASE_UPDATE_PLAN.md update/* (WP3 pure
                       # logic; later WPs append their update_*.c here).
                       "update/update_semver.c"
                       "update/stage_header.c"
                       "update/stage_image_verify.c" # RX-11: stage image verify (pure, host-tested)
                       "update/update_policy.c"
                       # WP4: the stager core (pure, host-tested) and its ESP/HTTP wiring.
                       "update/update_stage.c"
                       "update/update_stale_stage.c"
                       # WP8: pure URL/allowlist and release-JSON rules (host-tested).
                       "update/update_url.c"
                       "update/update_release.c"
                       "update/update_fetch_heap.c"
                       # WP8: the board-side GitHub fetch (TLS client, two tasks, four routes).
                       "update/update_fetch.c"
                       "update/update_http.c"
                       # WP9: persisted update repo and its ADMIN routes.
                       "update/update_settings.c"
                       "update/update_settings_http.c"
                       "update/update_install_record.c"
                       "update/update_install_http.c"
                       # 2026-09-28: shared login-lockout ladder, used by both
                       # web_auth_login_http.c and lcd_auth_state.c -- see
                       # login_backoff.h's doc comment.
                       "net/login_backoff.c"
                       "net/auth_reset_gesture.c"
                       # docs/WEB_AUTH_PLAN.md section 4/8 -- the pure session-table/
                       # timeout module, host-tested alongside login_backoff.c (same
                       # no-ESP-IDF-dependency discipline).
                       "net/web_auth_session.c"
                       "net/auth_reset_gesture_wiring.c"
                       "net/ota_interlock.c"
                       "control/heat_interlock.c"
                       "persist/ota_record.c"
                       "persist/boot_history.c"
                       "persist/trip_history.c"
                       "persist/recovery_switch.c"
                       "persist/boot_partition_verify.c"
                       "persist/flash_xip_lock.c"
                       "persist/persist_scratch.c"
                       "persist/autotune_az_persist.c"
                       "persist/flash_xip_lock_esp.c"
                       "http/ota_http.c"
                       "http/system_mode_gate_http.c"
                       "http/ota_http_esp.c"
                       "http/ota_http_pico.c"
                       "http/ota_http_recovery.c"
                       "http/ota_http_util.c"
                       "http/ota_image_crc.c"
                       "http/ota_esp_image_header.c"
                       # docs/HTTP_POST_OWNER_MIGRATION.md slice A1: the
                       # shared single-flight async-job helper, first used by
                       # safety_cfg_http.c's ct_auto_zero_post_handler().
                       "http/http_async_job.c"
                       # WEB_AUTH_PLAN.md section 5 -- fail-closed HTTP
                       # enforcement point. http_auth_enforce.c is pure
                       # logic (host-tested, test_http_auth_enforce.c);
                       # http_auth_http.c is the ESP-IDF httpd glue
                       # (untested by host tests by design, same split as
                       # ota_http.c above). http_session_iface.c
                       # and http_auth_policy_iface.c are the two real seam
                       # implementations (session module landed bc481c5a,
                       # policy/credential storage landed c3008eb8) -- see
                       # http_session_iface.h / http_auth_policy_iface.h.
                       # Their fail-closed *_iface_stub.c placeholders are
                       # deleted now that both real modules exist.
                       "http/http_auth_enforce.c"
                       "http/http_auth_http.c"
                       "http/http_session_iface.c"
                       "http/http_auth_policy_iface.c"
                       # 2026-09-17 adversarial-review follow-up (disclosure
                       # audit finding 2): the one shared, host-tested
                       # `may_disclose = !http_auth_policy_web_enabled() ||
                       # http_auth_caller_is_admin(req)` composition, used by
                       # wifi_provision_http.c's GET /status and
                       # readiness_http.c's crash-report checklist item --
                       # see http_auth_disclosure_gate.h's header comment.
                       "http/http_auth_disclosure_gate.c"
                       # WEB_AUTH_PLAN.md items 2/3/6/11 -- the security page's
                       # dispatch core (security_http_core.c, host-tested
                       # against a hand-built fake vtable) and its two real
                       # vtable implementations: security_backend_web_auth.c
                       # (wired to web_auth_store.h) and security_backend_
                       # placeholder.c (used before the real backend existed /
                       # for any role this backend doesn't cover). Previously
                       # host-test-only via build_host_tests.ps1's own SRCS
                       # list -- never linked into the real target, so this
                       # page compiled and ran nowhere on a real board. The
                       # *_stub.c seam placeholders are deleted now that both
                       # real modules (session table, policy/credential
                       # storage) exist -- see http_session_iface.h /
                       # http_auth_policy_iface.h.
                       "http/security_http_core.c"
                       "http/security_backend_web_auth.c"
                       "http/security_backend_placeholder.c"
                       # ESP glue for the above: route registration, request
                       # body parsing, and JSON response sending for
                       # GET /settings/security, GET /api/auth/config and
                       # POST /api/auth/security. Not host-tested (ESP-only,
                       # same split as web_auth_login_http.c) -- the pure
                       # logic it calls into is host-tested above.
                       "http/security_http.c"
                       # WEB_AUTH_PLAN.md section 6 -- the browser-side login:
                       # GET /login and POST /api/auth/login. web_auth_login.c
                       # is the pure role-selection logic (also linked into
                       # the host test build, App/test/build_host_tests.ps1);
                       # web_auth_login_http.c is the ESP-only glue that
                       # calls it, mints/hashes the session token via
                       # http_session_iface.h's exposed helpers against the
                       # SAME table http_auth_session_resolve() reads, and
                       # owns its own separate per-IP escalating backoff
                       # ladder (section 2/7: no lockout is shared across
                       # authentication surfaces).
                       "net/web_auth_login.c"
                       # Pure IPv4 subnet classifier for the login backoff's
                       # local-vs-remote rule (2026-09-20 owner requirement,
                       # see login_ip_scope.h) -- host-tested alongside
                       # web_auth_login.c, no ESP-IDF dependency.
                       "http/login_ip_scope.c"
                       "http/web_auth_login_http.c"
                       # WEB_AUTH_PLAN.md section 8, web-GUI half: the
                       # inactivity lock's status poll (GET /api/auth/session)
                       # and explicit extend (POST /api/auth/session/extend).
                       # ESP-only glue over http_session_iface.h's
                       # http_auth_session_status()/http_auth_session_touch();
                       # no session table or timeout value of its own.
                       "http/web_auth_session_status_http.c"
                       "net/ota_pico_relay.c"
                       "net/wifi_prov.c"
                       # wifi_prov.c split 2026-09-04 (ROADMAP.md M15 A3,
                       # "files over 1500 lines should be broken up where it
                       # makes sense") -- see wifi_prov_internal.h's own doc
                       # comment for the file map.
                       "net/wifi_prov_nvs.c"
                       "net/wifi_prov_link.c"
                       "net/wifi_prov_api.c"
                       "http/wifi_provision_http.c"
                       "common/web_encoding.c"
                       "http/zones_http.c"
                       # zones_http.c split 2026-09-01 (it had grown to 5628
                       # lines, the largest file in the firmware) along its
                       # natural seams -- see zones_http_internal.h's header
                       # comment for the full seam rationale. zones_http.c
                       # itself keeps hw wiring, page/URI registration, and
                       # the small sweep HTTP wrappers.
                       "persist/zones_config_store.c"
                       "persist/zones_config_cfg_fs.c"
                       "persist/profiles_cfg_fs.c"
                       # profiles filesystem move, 2026-09-07
                       # (docs/FILESYSTEM_USER_DATA.md section 5 step 4)
                       # -- read-through/dual-write bridge to the `cfg`
                       # LittleFS partition, one file per profile slot. See
                       # that file's header comment.
                       "persist/zones_config_accessors.c"
                       "http/zones_http_get.c"
                       "http/zones_http_post_parse.c"
                       "http/zones_http_post.c"
                       "http/zones_http_pid.c"
                       # zones_http_handlers.c split 2026-09-04 (ROADMAP.md
                       # M15, the 1500-line rule) -- see
                       # zones_http_internal.h's own doc comment for the file
                       # map.
                       "control/zones_current_sweep_engine.c"
                       "control/zones_current_sweep_task.c"
                       "persist/zones_config_json.c"
                       # zones_config_json.c split 2026-09-04 (ROADMAP.md M15,
                       # the 1500-line rule) -- see zones_config_json_
                       # internal.h's own doc comment for the file map.
                       "persist/zones_config_convert.c"
                       "persist/zones_config_migrate.c"
                       "persist/kiln_cfg_store.c"
                       "persist/kiln_package.c"
                       # docs/KILN_PROFILES_PLAN.md section 5.3 rows 2/3
                       # (2026-09-16) -- mints/compares a board id (eFuse MAC)
                       # for cross-board CT-calibration invalidation on
                       # kiln_cfg_store.c's package import.
                       "persist/kiln_board_identity.c"
                       # docs/KILN_PROFILES_PLAN.md item 5 -- the two-processor
                       # kiln-config apply transaction (docs/audits/kiln_swap_
                       # transaction_2026-09-14.md, wired to item 15's volatile
                       # install in docs/audits/kiln_swap_volatile_wiring_
                       # 2026-09-14.md). Host-tested since c2c9eff2 but never
                       # linked into the target build until now -- see this
                       # repo's tools/check_c_files_in_cmakelists.ps1 for why
                       # that gap is caught rather than silently shipping a
                       # host-only module.
                       "persist/kiln_cfg_swap.c"
                       # docs/KILN_PROFILES_PLAN.md item 5's "TASK PLACEMENT"
                       # acceptance criterion -- the dedicated task that runs
                       # kiln_cfg_swap_apply(), which must be neither the
                       # httpd worker (8192 B stack already at a 4832 B
                       # measured ceiling, and this transaction blocks for
                       # minutes) nor the flash worker (zones_config_import_
                       # blob() dispatches to it internally, so re-entering
                       # it deadlocks the board). See kiln_cfg_swap_worker.h.
                       "persist/kiln_cfg_swap_worker.c"
                       # docs/KILN_PROFILES_PLAN.md items 1/2/12 -- Pico-half
                       # packaging and package-identity hash for kiln_cfg_
                       # store.c's saved slots (walks the ESP-side mirror of
                       # CONFIG_PARAM_TABLE via an injected accessor pair,
                       # never a curated field list -- see kiln_package.h).
                       "persist/kiln_cfg_store_cfg_fs.c"
                       "persist/kiln_scope_cfg_files.c"
                       "persist/legacy_default_nvs.c"
                       "persist/profiles_scope_cfg_files.c"
                       "persist/retired_tuner_stores.c"
                       # kiln config slots filesystem move, 2026-09-07
                       # (docs/FILESYSTEM_USER_DATA.md section 5, "kiln
                       # config slots" item) -- read-through/dual-write
                       # bridge to the `cfg` LittleFS partition for the
                       # whole saved-configs store (one document, unlike
                       # profiles_cfg_fs.c's per-slot files -- see that
                       # module's own header comment for why).
                       "http/kiln_cfg_http.c"
                       "safety/safety_cfg_store.c"
                       # Owner request 2026-09-10 ("if i change the max temp
                       # in the web gui it should change it in the pico
                       # too."): safety_ceiling_policy.c is the pure decision
                       # logic (host-tested, App/test/test_safety_ceiling_
                       # policy.c), safety_ceiling_sync.c is its ESP-side
                       # glue to safety_cfg_store.c's cache and safety_cfg_
                       # http.c's confirm-by-readback writer -- see
                       # safety_ceiling_policy.h for the invariant/ordering
                       # rule both implement.
                       "safety/safety_ceiling_policy.c"
                       "safety/safety_ceiling_sync.c"
                       # 2026-09-14 owner decision ("if a config doesn't land
                       # and match on both sides then alarm and dissable
                       # heaters"): the reusable format-version+hash config
                       # identity comparator safety_ceiling_sync.c's
                       # enforcement calls, also intended for the planned
                       # multi-kiln config-swap feature to build on.
                       "safety/config_divergence.c"
                       "safety/safety_cfg_write.c"
                       "safety/ct_gain_write.c"
                       "safety/ct_param_unstage.c"
                       "control/zone_ct_plan.c"
                       "http/safety_cfg_http.c"
                       "http/ct_guided_cal_http.c"
                       "http/ct_guided_cal_common.c"
                       "http/ct_commission_http.c"
                       "safety/ct_commission_commit.c"
                       "control/ct_gcal_supervise.c"
                       "control/ct_guided_cal_engine.c"
                       "control/ct_commission_engine.c"
                       "control/ct_guided_cal_glue.c"
                       # GET /api/saftyfw_stack_margin -- surfaces
                       # safety_link_get_stack_margin() (SaftyFW's nine live
                       # per-task stack marks). Its own file, not folded into
                       # safety_cfg_http.c: unrelated data (task stack
                       # margins vs commissioning config), see its own
                       # header comment.
                       "http/safety_stack_margin_http.c"
                       # rules_http.c/rules_eval.c/rules_task.c (the "Relays &
                       # Rules" engine) were deleted 2026-08-27: relay/IO
                       # control moved into firing profiles as segments (see
                       # profile_executor.c's io_seg_* machinery) per the
                       # owner's request. See relay_authority.h's
                       # RELAY_OWNER_RULE comment for why that enumerator is
                       # still here even though nothing claims it any more.
                       "http/profiles_http.c"
                       # profiles_http.c split 2026-09-04 (ROADMAP.md M15, the
                       # 1500-line rule) -- see profiles_http_internal.h's own
                       # doc comment for the file map.
                       "http/profiles_catalog_http.c"
                       "http/profiles_edit_http.c"
                       # profiles_export_http.c -- single-profile JSON export/
                       # import (UI_PLAN.md "Open: ... profile import/export"),
                       # a separate module rather than a fourth split file: see
                       # its own header comment for why.
                       "http/profiles_export_http.c"
                       # docs/LIVE_PROFILE_EDIT.md pass 2: the five-route
                       # HTTP surface over pass 1's live_profile.c backend.
                       "http/profiles_live_http.c"
                       # WP9 (docs/WITNESS_CONE.md sec 5.2): POST /api/profile/live/witness, every action on the live-edit core.
                       "http/profiles_live_witness_http.c"
                       # profiles_builtin.c is hand-written and #includes the
                       # machine-generated profiles_builtin_table.inc, which is
                       # NOT listed here (it is not a translation unit).
                       "persist/profiles_builtin.c"
                       # Persisted "favorite" marks on profiles of BOTH kinds
                       # (saved slots and shipped catalogue entries). A
                       # favorite is a shortcut, not a move -- see
                       # profiles_favorites.h.
                       "persist/profiles_favorites.c"
                       # docs/LIVE_PROFILE_EDIT.md pass 1: the structural
                       # live-edit working slot + live_edit_v1 record, and the
                       # pure executor-side pickup/decision logic. No HTTP
                       # routes yet (pass 2).
                       "persist/live_profile.c"
                       "control/profile_executor_live_pickup.c"
                       "control/profile_feasibility.c"
                       "http/readiness_http.c"
                       # SETUP_WIZARD_PLAN.md step 3: the /setup page shell.
                       "http/setup_wizard_http.c"
                       # SETUP_WIZARD_PLAN.md step 2: GET/POST /api/setup/progress.
                       "http/setup_progress_http.c"
                       "hw/board_temps.c"
                       # board_temps_http.c split out of board_temps.c 2026-09-05
                       # (HW_ABSTRACTION.md "drivers/ layering" item 3): the
                       # httpd handler/registration, kept apart from the hw-layer
                       # driver so board_temps.c has no esp_http_server.h/
                       # wifi_provision_http.h dependency.
                       "http/board_temps_http.c"
                       "control/pid.c"
                       "control/pid_fuzzy.c"
                       # ADAPTIVE_FUZZY_EVALUATION.md sec 3: the confidence
                       # gate (L/tau authority cap, c/4 schedule, oscillation
                       # backstop) -- pure, host-testable, no globals, same as
                       # pid_fuzzy.c itself.
                       "control/pid_fuzzy_confidence.c"
                       "control/thermal_guard.c"
                       "control/tc_lag_comp.c"
                       "control/on_off_trigger_decide.c"
                       "control/thermo_combine.c"
                       "control/thermo_channel_read.c"
                       "control/tc_reading_hold.c"
                       "control/cone_table.c"
                       "control/cooling_estimate.c"
                       "control/cooling_service.c"
                       "control/cooling_text.c"
                       "control/heatwork_estimator.c"
                       "control/witness_cone.c"
                       "control/autotune_allzones_ident.c"
                       "control/witness_learn.c"
                       "control/witness_tc.c"
                       "control/witness_hotstart.c"
                       "control/witness_trim.c"
                       "control/witness_record.c"
                       "control/heat_enable.c"
                       "control/relay_off_tracker.c"
                       "control/heater_output.c"
                       "control/zone_coupling_solve.c"
                       "control/s8_rate_guard_estimate.c"
                       "control/profile_executor.c"
                       # profile_executor.c split 2026-09-01 ("files over
                       # 1500 lines should be broken up where it makes
                       # sense" -- it had grown to 4962 lines, the last of
                       # that day's four biggest firmware files). See
                       # profile_executor_internal.h's own doc comment for
                       # the seam rationale.
                       "control/profile_executor_feedforward.c"
                       "control/profile_executor_firing_stats.c"
                       "persist/firing_stats_cfg_fs.c"
                       "persist/firing_trace.c"
                       "persist/firing_trace_glue.c"
                       "persist/web_auth_store.c"
                       # docs/TOTP_PASSWORD_RESET_PLAN.md WT-A/WT-D: TOTP core
                       # (SHA-1/HMAC/HOTP, host-tested) and its kiln_auth NVS store.
                       "net/totp.c"
                       "persist/totp_config.c"
                       # docs/TOTP_PASSWORD_RESET_PLAN.md WT-A part 2: the HTTP
                       # routes on top of the WT-A core above. totp_http_core.c
                       # is the pure/host-tested token-lifecycle and pending-
                       # secret state machine; auth_totp_http.c is the ESP-only
                       # httpd glue (enrollment, status, forgot/reset).
                       "http/totp_http_core.c"
                       "http/auth_totp_http.c"
                       "control/profile_executor_relay_io.c"
                       "control/profile_executor_config_reload.c"
                       "control/profile_executor_pid_tick.c"
                       "control/profile_executor_start.c"
                       "control/profile_executor_run.c"
                       "control/profile_executor_autotune.c"
                       "control/profile_executor_at_boot_pi.c"
                       "control/autotune_boot_pi_wire.c"
                       "control/profile_executor_status.c"
                       "control/profile_executor_ramp_assist.c"
                       "control/profile_executor_ridethru.c"
                       "control/ridethru_window.c"
                       "control/profile_executor_weak_release.c"
                       "control/adaptive_tune.c"
                       # adaptive_tune.c split 2026-09-01 ("files over 1500
                       # lines should be broken up where it makes sense" --
                       # it had grown to 1498/1500 lines and the P1 baseline
                       # persistence + P2 re-justified cumulative bound would
                       # have pushed it over). See adaptive_tune_internal.h's
                       # own doc comment for the seam rationale.
                       "control/adaptive_tune_model.c"
                       "control/adaptive_tune_ki.c"
                       "http/adaptive_tune_http.c"
                       "control/autotune_engine.c"
                       "control/autotune_engine_guard.c"
                       "control/autotune_engine_allzones.c"
                       "control/autotune_engine_allzones_fit.c"
                       "control/autotune_engine_allzones_trace.c"
                       "control/autotune_engine_allzones_guard.c"
                       "control/autotune_engine_allzones_relay.c"
                       "control/autotune_engine_allzones_accept.c"
                       "control/autotune_az_accept.c"
                       "control/autotune_boot_pi.c"
                       "bridge/gpio_probe.c"
                       "common/stack_margin.c"
                       "common/dram_watch.c"
                       "common/startup_faults.c"
                       ${SIM_SRCS}
                       INCLUDE_DIRS "." "bridge" "common" "control" "http" "hw" "net" "owners" "persist" "safety" "sim" "ui" "update" "../../../hwAbstraction/interface"
                       PRIV_INCLUDE_DIRS "${CMAKE_CURRENT_BINARY_DIR}"
                       EMBED_TXTFILES ${KILNCTL_GZIP_ASSET_FILES}
                       EMBED_FILES "${KILNCTL_SAFTYFW_SLOTA_BIN}" "${KILNCTL_SAFTYFW_SLOTB_BIN}"
                       REQUIRES esp_driver_i2c esp_driver_spi esp_driver_uart esp_driver_gpio
                                esp_driver_tsens esp_driver_ledc
                                esp_wifi esp_netif esp_event nvs_flash esp_http_server esp_timer
                                esp_partition kilnlink mbedtls lwip app_update esp_rom lvgl mdns
                                esp_hw_support esp_hal_wdt
                                espcoredump hwabstraction_esp
                       PRIV_REQUIRES spi_flash bootloader_support spiffs joltwallet__littlefs
                                    esp_http_client esp-tls)

# Firmware version info (git commit/dirty flag/build timestamp), regenerated
# on *every* build invocation -- not just when CMake reconfigures -- so it
# can't go stale. A plain add_custom_command keyed on file dependencies
# would only rerun when one of its DEPENDS changed; add_custom_target has no
# such tracking and Ninja/Make always re-executes it, which is what we want
# here. uart_bridge.c includes the generated build_info.h.
find_package(Git QUIET)
if(GIT_EXECUTABLE)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --show-toplevel
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE FW_GIT_TOPLEVEL
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
endif()
if(NOT FW_GIT_TOPLEVEL)
    set(FW_GIT_TOPLEVEL ${CMAKE_SOURCE_DIR})
endif()

set(BUILD_INFO_HEADER "${CMAKE_CURRENT_BINARY_DIR}/build_info.h")
add_custom_target(drivers_build_info ALL
    COMMAND ${CMAKE_COMMAND}
        -DOUT=${BUILD_INFO_HEADER}
        -DPROJECT_ROOT=${FW_GIT_TOPLEVEL}
        -DTHIS_PROJECT_DIR=${CMAKE_SOURCE_DIR}
        -DCONFIGURED_RELEASE_VERSION=${KILN_CONFIGURED_RELEASE_VERSION}
        -DCONFIGURED_PROJECT_VER=${KILN_CONFIGURED_PROJECT_VER}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/gen_build_info.cmake
    BYPRODUCTS ${BUILD_INFO_HEADER}
    COMMENT "Regenerating build_info.h (git commit/dirty/build time)"
    VERBATIM
)
add_dependencies(${COMPONENT_LIB} drivers_build_info)
if(TARGET saftyfw_bench_guard)
    add_dependencies(${COMPONENT_LIB} saftyfw_bench_guard)
endif()

# lvgl_mem_psram.c implements LVGL's LV_STDLIB_CUSTOM allocator hooks
# (lv_malloc_core/lv_free_core/...). liblvgl.a references those symbols but is
# linked BEFORE this component's archive, so with plain archive semantics the
# linker has already passed them by and fails with "undefined reference to
# lv_malloc_core" pointing inside liblvgl.a -- which looks like an LVGL fault
# rather than a link-order one.
#
# idf_component_add_link_dependency(FROM lvgl) tells the build to link lvgl
# against this component, which is exactly the supported way to satisfy a
# library's externally-implemented hooks. Adding lvgl to this component's
# REQUIRES would not help: that is the dependency that already exists, and in
# the wrong direction for this.
idf_component_add_link_dependency(FROM lvgl)

# update/update_fetch.c's g_update_image_id sits in .rodata_custom_desc (right after the app
# descriptor) but nothing references it and the IDF linker script has no KEEP for that
# section, so --gc-sections dropped it (found by inspecting the built .bin). -u makes it a
# root so the stage-upload gate can read the schema versions out of the image.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u g_update_image_id")

# 2026-09-16: an implicit function declaration is a HARD ERROR in this
# component, not a warning.
#
# Why: drivers/safety/safety_ceiling_sync.c called a write primitive that
# lived in drivers/http/. An attempt to close that layering inversion by
# deleting the #include left the call with no prototype in scope; C assumed
# "extern int f()", the float argument went through default argument
# promotion, and THE PICO ABS-MAX-TEMP CEILING WAS WRITTEN AS 0. The compiler
# only warned. A host test was the only thing that caught it.
#
# This covers every first-party driver source -- safety/, persist/, http/,
# control/, net/, owners/, ui/, hw/ -- since they all compile into
# ${COMPONENT_LIB}. PRIVATE, so it never leaks onto vendored/managed
# components (lvgl, joltwallet__littlefs) that are not ours to fix.
# -Werror=implicit-int and -Werror=int-conversion are the two adjacent
# failure modes of the same missing-declaration class and cost nothing.
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Werror=implicit-function-declaration
    -Werror=implicit-int
    -Werror=int-conversion
)

# REVIEW_LCDFX9 HIGH-1: drivers/ui sources compile with -Werror=shadow. A block-scope
# a local constant that redefines a gate role token as the lower role (or a local function
# pointer named like a gate/predicate) compiles silently under -Wall, turns an ADMIN
# gate into a USER gate and is invisible to tools/check_lcd_admin_gates.ps1's text rules.
# That check asserts this block is present. Per-source property, so it never leaks onto
# the rest of the component.
file(GLOB _kiln_lcd_ui_sources "${CMAKE_CURRENT_LIST_DIR}/ui/*.c")
set_source_files_properties(${_kiln_lcd_ui_sources} PROPERTIES COMPILE_OPTIONS "-Werror=shadow")
