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
| `kiln_cfg_store.c` ceiling refusals (3 texts) | safety-processor ceiling vs the highest zone Max temp, package ceiling | ABS | `kiln_cfg_http.c` (escaper), backup restore refusal (`backup_import.c`, plain text, `unit_text_render_inplace`), logs |
| `safety_trip_words.h` trip cause (already) | S1..S12 numbers | ABS/DELTA | LCD diagnostics/safety pages, dashboard status route |
| `profile_executor.c` live-edit refusal (already) | ramp/target | ABS/DELTA | LCD (`ui_page_edit_firing.c`, now also the direct "Refused:" exit), profile JSON via `profiles_http_json_escape` -> now the shared escaper |
| `safety_cfg_http.c` rate guard "LOOSEN" sentence | rate C/min | converted with `unit_pref_convert` (direct JSON, no escaper) | `/api/safety_cfg/...` reason string; the two named `*_c_per_min` fields stay C |

## B. Already in the user's unit before this package (no change)
Profile validator range texts with `%s` unit suffix (`profiles_edit_http.c`, `profiles_http.c` ramp/target ceilings),
`cross_zone_start_refuse.h`, autotune status line (`dashboard_autotune_http.c` suffix), LCD pages (`ui_page_*` use unit_pref).

## C. Field names in range texts (WEBUNIT-2)
Every range or refusal text a person can see names the field as the page labels it and carries its numbers through the markers; no `_c` name stands next to a
number. One-line list (producer -> text, kind):
- `live_edit_apply.c` (markers, LCD "Refused:" line renders): "segment N: target temperature must be between 32F and 3659F" (ABS), "ramp rate ... 0F/hr and 1800F/hr" (DELTA), "hold time must be between 0 and 1440 min".
- `profiles_http.c` validator and `profiles_edit_http.c` form parse (no markers: written in the user's unit with `unit_pref_convert`/suffix, like the neighbouring ramp-ceiling texts, because the parse error is sent raw into JSON): "segment N: target temperature must be between 32 F and 3659 F", "ramp rate is missing or not between 0 F/hr and 1800 F/hr", "hold time is missing or not between 0 and 1440 min", rule "temperature threshold is not a valid number"; `profiles_validate.c`: "rule N: temperature threshold must be between 32 F and 3659 F".
- `zones_http_post_parse.c`: "zone Temperature hysteresis is out of range (0 = firmware default 3.6F)" (DELTA) and the other zone fields by their page labels (Calibration offset, Runaway margin, Cross-zone plausibility, Guard 1 progress/arrival band, Minimum rise rate, Max ramp rate, Max temp, Min temp, Wrong-direction rate, Runaway rate, Approach-rate cap, Fuzzy error band, Fuzzy rate band); `zones_http_post.c` renders a marked text before `httpd_resp_send_err` (`zones_post_send_refusal`) and sends a text without a marker as it is. `zones_config_json.c` (restore and validate) says the same in words, no number.
- `profile_executor_run.c` start refusal: "its Max Temp is 0 ... set Max Temp for this zone" (no unit letter). `aux_outputs_http_core.c`, `readiness_http.c`: "Hysteresis", "Max temp" in words.
- `thermal_guard.c` guard 5: "2552.0F >= Max temp 2372.0F", "Min temp" (was `max_temp_c`, `min_temp_c`).
- `kiln_cfg_store.c` ceiling refusals: "safety-processor ceiling (5432.0F)" (was `abs_max_temp_c=5432.0F`), "has no ceiling temperature set".
- `backup_import.c` restore page (rendered by `backup_import_refusal_in_user_unit`): "target temperature / ramp rate is missing or out of range", "Max temp or Min temp ...", "the model fit temperature ...", "witness offset of zone N: the offset must be within 90F either way ...", "the safe opening temperature must be between 100.0F and 300.0F".
- Thermocouple type range and notes on `zones_page.html` and `setup_wizard_page.html`: the table keeps Celsius, `tcRangeText` / `tcNoteText`, redrawn by `tcRefreshUnits` when the unit arrives or changes (a page starts in C until `/api/status` answers), write the range ("32 to 3308 °F") and the notes ("~122 °F") in the chosen unit.
Still Celsius or API names on purpose: `timing profile ..._c` texts of `zones_config_json.c` (advanced tuning, no unit-bearing number), profile-export `temp_c` validator texts of `profiles_export_http.c` (machine format),
`backup_import_aux_num` / `backup_import_zone_num` generic "<field> out of range" texts (the field name comes from the backup file's own key), all `ESP_LOG*` lines, event log, firing trace, NVS blobs, PC link, backup export,
`pid_autotune.c` (removed old tuner), `profile_executor_config_reload.c` log line. PcTools matches none of the old texts (checked: only fake strings in tests).

## C2. Buffers (longest text in F)
| Buffer | Longest text in F | Size |
|---|---|---|
| `live_edit_apply` err (LCD, `char err[128]`, `msg[144]`) | "segment 12: ramp rate must be between 0F/hr and 1800F/hr" 58 B + "Refused: " | fits |
| `profiles_edit_http` `err_msg[128]` | "segment 12: target temperature is missing or not between 32 F and 3659 F" 73 B | fits |
| `zones_post_send_refusal` scratch `text[96]` | marked text only: "zone Temperature hysteresis is out of range (0 = firmware default 3.6F)" 72 B (texts without a marker, up to 179 B, bypass it) | fits |
| `backup_import` job `err_msg[160]` | "zone tuning entry 3: the model fit temperature and ambient temperature must both be given" 90 B; witness text 105 B | fits |
| `thermal_guard` `detail[96]` | "2552.0F >= Max temp 2372.0F" shorter than before | fits |

## D. Page scripts that parse these texts
Searched `app.js`, `main_page.html`, `zones_page.html`, `diagnostics_page.html`, `safety_page.html`, `setup_wizard_page.html`:
`fault_reason`, autotune result and cfg errors are shown verbatim (`kcEscapeHtml`); the autotune result logic keys on result
codes (`relay_limit`, `relay_done`), not on the message text. No script parses a number out of a marked text. The rendered
text has "F" or "C" glued to the number as before (`1400.0F`, `0.90F/min`).
