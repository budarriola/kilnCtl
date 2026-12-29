# WEBUNIT: texts with a temperature or a rate that can reach a web page, the LCD or an error answer

Mechanism (one, extended): `unit_text.h` markers `UT_ABS` (0x01 'C', absolute: C*9/5+32) and `UT_DELTA` (0x02 'C',
difference or per-time rate: C*9/5, no +32; "/min" or "/hr" stays after it). Web exit = `kiln_json_escape_ctl()`
(`common/json_escape_ctl.h`, renders by `kiln_json_fahrenheit`, kept by `unit_pref.c`); every `*_http.c` `json_escape`
delegates to it. LCD exits and the plain-text restore refusal call `unit_text_render_inplace`. Machine exits are plain Celsius
without the marker byte: backup export `kiln_json_escape_ctl_plain()`, PC link `uart_bridge_ext_put_lstring()`, PC log
`uart_log_vprintf()`, telemetry `telemetry_sanitize_token()`. Only stored records keep the marker. Rounding = decimals as written.
The same JSON routes serve the pages and the PC tools: a run log taken over the web holds the text in the unit chosen on the
board, with its letter at the number.

## A. Marked now (producer -> exits)

| Producer | Texts | Kind | Exits |
|---|---|---|---|
| `thermal_guard.c` `trip()` -> `state->detail[96]` | max/min temp, frozen reading, heating failed (rise, need), relay swing, falling rate, welded relay (rise, rate), drift texts (rise, fell, needs, band), cross-zone (reading, peer, delta, limit) | ABS for readings/limits, DELTA for rises/bands/rates | web: `fault_reason` in `/api/profile_exec/status`, zone faults, last-run record (dashboard_json.c, escaper renders); autotune msg (below); logs and PC link (marker byte dropped, plain C); stored: run_state last run (marker kept, `unit_text_trim_cut` at the 64 B copy) |
| `autotune_engine_allzones_relay.c` `w->msg[128]` | welded relay at limit, limit reached, weak element, over relay limit, "relay guard tripped: <guard detail>" | ABS / DELTA | web: autotune status JSON (escaper); LCD: autotune end line in `ui_page_home_refresh.c` (`unit_text_render_inplace(fs_buf)`); logs plain |
| `kiln_cfg_store.c` ceiling refusals (3 texts) | abs_max_temp_c vs zone max_temp_c, package ceiling | ABS | `kiln_cfg_http.c` (escaper), backup restore refusal (`backup_import.c`, plain text, `unit_text_render_inplace`), logs |
| `safety_trip_words.h` trip cause (already) | S1..S12 numbers | ABS/DELTA | LCD diagnostics/safety pages, dashboard status route |
| `profile_executor.c` live-edit refusal (already) | ramp/target | ABS/DELTA | LCD (`ui_page_edit_firing.c`, now also the direct "Refused:" exit), profile JSON via `profiles_http_json_escape` -> now the shared escaper |
| `safety_cfg_http.c` rate guard "LOOSEN" sentence | rate C/min | converted with `unit_pref_convert` (direct JSON, no escaper) | `/api/safety_cfg/...` reason string; the two named `*_c_per_min` fields stay C |

## B. Already in the user's unit before this package (no change)
Profile validator range texts with `%s` unit suffix (`profiles_edit_http.c`, `profiles_http.c` ramp/target ceilings),
`cross_zone_start_refuse.h`, autotune status line (`dashboard_autotune_http.c` suffix), LCD pages (`ui_page_*` use unit_pref).

## C. Left in Celsius on purpose
- Field-named API range texts: `target_c out of range (0-2500)`, `ramp_c_per_hr ...`, `temp_c not a finite number` (the name says C, the page posts C).
- `backup_import.c` restore texts (`+-%d C`, `guard_drift_hysteresis_c`): stored-data restore, field names in C.
- All `ESP_LOG*` lines, event log, firing trace, NVS blobs, PC link (UART), backup export (`kiln_json_escape_ctl_plain`).
- `pid_autotune.c` fit texts (`degC/duty` plant gain, model refusals): old one-zone engine, not shown on web/LCD (removed tuners).
- `profile_executor_config_reload.c` "C/hr" is a log line only.

## D. Page scripts that parse these texts
Searched `app.js`, `main_page.html`, `zones_page.html`, `diagnostics_page.html`, `safety_page.html`, `setup_wizard_page.html`:
`fault_reason`, autotune result and cfg errors are shown verbatim (`kcEscapeHtml`); the autotune result logic keys on result
codes (`relay_limit`, `relay_done`), not on the message text. No script parses a number out of a marked text. The rendered
text has "F" or "C" glued to the number as before (`1400.0F`, `0.90F/min`).
