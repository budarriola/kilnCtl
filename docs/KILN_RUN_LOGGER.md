# Kiln run logger

A read-only PC-side logger for the owner's real kiln. It records a run, such as the first all-zones autotune, so the run can be watched live and later compared with the host simulations. Code: `tools/PcTools/src/kilnctrl/kiln_run_logger.py`. Tests: `tools/PcTools/tests/test_kiln_run_logger.py`.

## Start and stop

Dry run, one cycle, then exit (reads the start snapshot, one poll and the end snapshot):

    uv run --project tools/PcTools python -m kilnctrl.kiln_run_logger --host <kiln address> --once

Long run, detached, folder and PID printed:

    powershell -ExecutionPolicy Bypass -File tools\PcTools\scripts\kiln_run_logger.ps1 -KilnHost <kiln address> -Period 10 -MaxHours 20

Stop it with `Stop-Process -Id <PID>` (that PID only). It writes the end snapshot on a clean stop. A hard kill loses at most the current line.

Check progress without touching the kiln:

    uv run --project tools/PcTools python -m kilnctrl.kiln_run_logger --status logs\kilnrun_<stamp>

Options: `--host` (or env `KILNCTL_KILN_HOST`), `--period` (default 10 s, minimum 5 s), `--out`, `--max-hours` (default 24), `--once`, `--status`. The address is never written to a tracked file. Web credentials come only from the User-scope variables `KILNCTL_WEB_USERNAME` and `KILNCTL_WEB_PASSWORD` and are never printed or stored.

## Files in `logs/kilnrun_<YYYYMMDD_HHMMSS>/`

- `poll.jsonl`: one line per cycle: `{"t": unix, "exec": ..., "status": ..., "control": ..., "autotune": ..., "lat": {...}}`. Every N-th cycle (6) also `"safety"`, `"board_temps"`, `"zones_diag"`. This is a superset of the shape in `http_capture_log.py`, so the existing parser reads it. A cycle with a failed request is a partial line with an `"errors"` key. A cycle with no usable body is a `{"kind": "error"}` line.
- `readings.csv`: one row per cycle, stable header, missing values empty. Columns: time (ISO and elapsed s), per zone temp, setpoint, duty, relay, amps, mode, faulted, heat blocked; safety thermocouple (`safety_tc_c`, the `safety_temp_c` field); run state, segment, target, lock and weak-release masks, fault; autotune state, phase, sub phase, flags and flag names, zone, stated and taken test temperature, estimate remaining; trip reason, trip and warn masks, safety state, heat block sources, link age and bad frames; heap, uptime, reset reason, firmware version; poll latency and error count. Amps are `ct_current_a` by index, so index n is zone n only if the CT map is the identity.
- `events.log`: one line per change: run state, segment, autotune state, phase and flags set or cleared, trip or guard change, zone fault, reboot (uptime went backwards), polling gap over 60 s, re-login, poll errors.
- `snapshot_start.json`, `snapshot_end.json`: the read-only configuration endpoints. The end snapshot is written when the run (profile or autotune) returns to idle after having been active, or on clean stop, and adds the coupling matrix. The autotune trace is saved as `autotune_trace_end.csv` at the same time. Secret-looking keys (password, psk, token, totp, cookie, salt, hash, sid, api key) are replaced by `<stripped>`. On restart a second snapshot gets a `_2` suffix, nothing is overwritten.
- `console.out`, `console.err`: written by the launcher.

## Endpoints (all GET)

Every cycle, one request at a time:

- `/api/status`: `dashboard_status_http.c` with `dashboard_json.c`. Relays, thermocouple channels, safety temperature (J7), CT amps, power, safety trip and warn masks, link health, heap, uptime, reset reason, firmware version.
- `/api/profile_exec`: `dashboard_exec_http.c`. Run state, segment, per-zone temperature, duty, relay, faults, lock, weak release.
- `/api/control`: `dashboard_exec_http.c`, `control_status_get_handler`. Per-zone duty breakdown.
- `/api/autotune`: `dashboard_autotune_http.c`, `autotune_status_get_handler` and `az_status_append`. Phase, flags and names, stated and taken test temperature, estimate, per-zone results.

Every 6th cycle:

- `/api/thermo/faults`, `/api/board_temps`, `/api/zones_diag`: `diagnostics_http.c`, `board_temps_http.c`, `zones_http.c`.

In the start and end snapshots:

- `/api/zones` (`zones_http.c`), `/api/watchdog_cfg` and `/api/ramp_assist` (`diagnostics_http.c`), `/api/safety/commissioning` and `/api/safety/rate_guard/auto` (`safety_cfg_http.c`), `/api/aux_outputs`, `/api/zones/ct_channel_map`, `/api/setup/progress`, `/api/readiness` (`readiness_http.c`), `/api/sim`, `/api/boot_guard` (`ota_http.c`), plus `/api/status` and `/api/autotune`. The end snapshot adds `/api/autotune/matrix` and `/api/autotune/trace.csv`.

A path not in the allowlist in the module is refused in code.

## Safety properties

- Only GET. One wrapper (`KilnReadClient.request`) refuses any other method and any path outside the allowlist. Unit tests cover POST, PUT, DELETE, PATCH, HEAD and state-changing paths.
- Login safety: the kiln locks out failed logins per IP, and this PC's browser shares the logger's IP. So the logger never retries a login the kiln rejected. If the credentials are missing from the environment, no login is sent at all. After the first login the kiln rejects (wrong credentials, lockout or rate limit, any HTTP 4xx, no session cookie) login is switched off for the rest of the run and `events.log` gets one line saying so and why (never the credentials). Pure network failures do not switch it off, but after 3 in a row the spacing between attempts becomes 10 minutes. A good re-login after session expiry is still allowed, at most once per minute. With login off, a path that answers 401 is recorded as an error for that path, the other paths keep being polled (no long backoff while some answer), and the 401 path is retried only every 30th cycle. The logger never calls logout. The console line and `--status` show `session=` logged-in, anonymous or login-disabled.
- The one non-GET is the login the firmware's web auth needs. It is sent by the existing `http_auth.login`, only after a GET answered 401, at most once per minute.
- One request at a time, 5 s timeout each, connection closed after each request, no system proxy. Default 10 s between cycles. After errors the wait is 10, 20, 40, then 60 s, and a good cycle resets it.
- Any exception in a poll is caught, counted and logged. The loop continues.
- Each line is flushed as written. Files are opened for append. Nothing is truncated or deleted.
- Credentials are read from the environment, never written. Response bodies pass through the same secret stripper.

## After the run

Feed the poll file to the existing analysis, for example the `log_analyze` MCP tool with `logs/kilnrun_<stamp>/poll.jsonl`, or in Python `kilnctrl.http_capture_log.parse_http_capture_jsonl(path)`. The CSV opens directly in a spreadsheet or pandas for heating rate against duty, zone spread and current plots. Compare autotune phases with `events.log`. Keep the folder: captured run data is never deleted by any script.
