# Dashboard status keys that are easy to misread

Only the keys that have been misread. Temperatures are always degrees C on the wire; the page converts.

## GET /api/status: trip state
- `safety_tripped` (bool): a trip is latched NOW, by the same predicate the start gate uses (`relay_authority_pico_tripped()`: the cached DIAG
  state is TRIPPED, at any age, or a TRIP_EVENT arrived after the last DIAG). It is a cached value: when the link goes stale it keeps its last
  value (it does not fall back to false), and it is false when the link never answered. The Clear button is enabled only when it is true and `safety_ready` is not false. The safety page therefore shows `TRIPPED` whenever it is
  true, `Last trip (link down, state unknown)` when `safety_ready` is false and it is not true, `Last trip (cleared)` for a record with the link
  ready and it false, and the original title otherwise (no record, or firmware without the key).
- `trip_reason`, `trip_event_age_ms`, `trip_reason_words`, `trip_*`: the LAST trip record. It outlives the trip, so it is not evidence that a trip is active.
- `diag_state` / `diag_trip_reason`: the cached DIAG frame, at any age (`diag_age_ms` / `diag_frame_age_ms` say how old). `safety_heating_enabled`
  (STATUS frame) and `heat_block_sources` (the ESP's own block mask) are separate live state.
- `safety_relay_energized` (null until known): the safety relay K4 is commanded closed now. There is no separate `k4_closed` key.
- `relays` entries are `{"relay":N,"on":b}` with N from 1; `relay` 4 is expander relay R4, not K4.

## GET /api/profile_exec: autotune_active
- `autotune_active` (bool, top level, public like the rest of the route, no login): an all-zones autotune is active in ANY phase (bring-up, relay phase where `state` is `idle`, hand-over, firing phase with `profile_id` 255). It is the engine's lock-free state read, at most one poll stale. `false` does not prove there is no run (a single-zone autotune is not counted, and older firmware omits the key: read a missing key as false). The sticky Stop bar shows for `running`/`paused` or `autotune_active`, and its confirmed stop is always `POST /api/profile_exec/stop` (the executor halt also ends the all-zones engine run when the executor is idle). The bar holds a confirmed stop back only when the last good status shows a different run (an autotune dialog against a running or paused user firing, a firing dialog against an autotune); a failed read or no status means send.

## GET /api/profile_exec: witness.hold_clock
- `witness.hold_clock` (0, 1, 2; inside the `witness` object, not top level): cone (witness) peak hold only, and 0 unless the run is RUNNING. 0: not dwelling on a witness segment, or neither the ramp lock nor the arrival gate holds the dwell. 1: the hold timer is stopped and the hold IS stretched: the ramp lock holds the dwell (reported whether or not the arrival gate waits, so also right after resume, on a step peak's first ticks and with the gate budget used up), or the gate waits and the median zone has not arrived, or the too-hot rule resets the timer (the dwell began above target+band and a zone is still above band, so the hold is not counting). 2: the gate still waits for a zone, the median zone has arrived and nothing freezes or resets the timer, so the hold timer is running (the hold is NOT stretched; the late zone gets less than the full hold). `ramp_stretch_total_s` keeps counting the gate wait in both 1 and 2 (the adaptive-tune stretch exclusion reads it), so use `witness.hold_clock`, not that number, to say whether the hold is stretched.

## GET /api/profile_exec: zones[]
- `actual_c`: the lead-compensated reading the PID uses (equals the measured reading when no sheath-lag setting is on).
- `tc_lag_corr_cc` (int, centi-degC): the lead, `actual_c - measured`. The dashboard shows the MEASURED reading (`actual_c - tc_lag_corr_cc/100`) on
  zone tiles, the J7 tile, the run card list and the lag banner, plus a `lag +x` tag (a difference, in the selected unit) while a firing is active and
  the lead is 0.5 C or more. The controller error in the PID popup is the controller's own (compensated) value and is labelled so.
  `/api/control` carries the same value as `tc_lag_corr_c` (float).
- `cool_slow` (bool): the notice "Cooling slower than programmed: heat is off and the kiln is cooling as fast as it can. The guards keep watching."
  True only while the executor state is RUNNING and this zone is active, not faulted and not riding through a thermocouple fault, and either guard 4
  has judged the off, above-band zone to be cooling slower than programmed (`cool_exempt_now`) or the PID zone is at duty 0 and more than 2 C above its
  setpoint for 60 s (`cooling_limited`), AND the measured temperature fell at least 0.3 C in each of two consecutive 120 s windows (one non-falling
  window turns it off; no completed window yet, a sensor outage, run start, pause and resume all mean not falling). It cannot prove there is no fault:
  a relay that welds mid-cool keeps it up for about 240 s, so the guards remain the safety net. The page hides the duty tag while PAUSED.
- `cooling_limited` stays on `/api/control` only, with its old PID-only meaning.

## History (graph, `GET /api/history.csv`, firing trace)
Stored per zone: the MEASURED temperature (calibrated, NOT lag-compensated: the number the tiles show) and the lag lead. The controller's value
(what the PID and the guards use) is measured + lead.
- Ring (640 samples, 30 s): measured int16 deci-degC, lead int16 centi-degC (clamped to +-60 C); slot 24 B (was 18), 15360 B of PSRAM (was 11520).
- `GET /api/history.csv`: every old column keeps its name and position. `z<N>_actual_c` is now the MEASURED temperature (it was the compensated one:
  every reader was checked: the web graph, the LCD graph and the PcTools WEB-DASH-09 case, none of which needs the compensated value). New columns at the END of each row, after `zone_mask`: `z0_lead_c,z1_lead_c,z2_lead_c`
  (degC, 2 decimals, `nan` with an invalid reading). Controller value = `z<N>_actual_c + z<N>_lead_c`. The web graph and the LCD graph plot the measured column.
  A CSV from older firmware has no lead columns and its `z<N>_actual_c` is the compensated value.
- Durable firing trace (`GET /api/firing_trace?id=N`): file format FTR3, 26 B per sample (was 20). `z<N>_temp_c` is the measured temperature; `z0_lead_c,z1_lead_c,z2_lead_c`
  are appended after `segment` (2 decimals, empty when the zone was inactive or its reading invalid). Response header `X-Firing-Temp-Kind: measured`, and `temp_kind` in the list JSON.
  Files written before FTR3 (FTR2, still readable) export the temperatures as they were stored, i.e. the compensated value; their lead columns are named `z<N>_lead_unknown_c` and EMPTY (unknown), and
  `X-Firing-Temp-Kind: compensated` / `"temp_kind":"compensated"` says so. The zones page firing list says `temperatures: controller value (older record)` for such entries. Do not mix the two kinds in one plot without checking it.
- Still the controller's (compensated) value, and labelled so on the page: firing statistics (Firing quality table on the Zones page) and the run-quality headline.
- Start refusal after a safety trip (web start, LCD "Cannot Start", readiness gate, autotune start, resume): `the safety processor tripped (<trip names>). Fix the cause, then press Clear Trip on the Safety page (admin login needed)`; the readiness-gate path prefixes `refused -- `, the relay-authority path appends ` -- <what>`.
  Variants: S9 first with `NOT clearable here: remove power at the breaker and inspect the contactor`; S13/config-corrupt/self-test say `Power-cycle the safety processor`; S7 says release the E-stop first; S6a says `The main controller signalled a fault (a reboot can cause it): check the Safety page, then press Clear Trip (admin login needed)` (S6a means the main controller drove the fault line, a reboot is only one cause); the TEST trip says `Clear the trip on the Safety page when the test is done (admin login needed)`.

## GET /api/profile_exec: ct_none
- `ct_none` (integer, present only when non-zero): the "relay is on but no current flows" notice. Bits 0 to 2 are zones (bit n = zone n+1): the zone's relay was commanded on, K4 was known closed, the link and the zone's own current sensor were fresh, and for 20 usable seconds the current stayed below the weld threshold. Bit 7 (128) is added when at least two zones show it and every zone that had a usable current sensor this run shows it: name the main contactor or the supply, not the elements. Bit 6 (64) is added with bit 7 when the safety E-stop flag was set while the notice was raised: the page names the emergency stop as the likely cause. Advice only: it never trips, never gates a start and never changes guard 1, 2, 7 or the Pico. It is kept after the run ends until the next start, so an idle status can still carry it. Absent means no notice, or no zone has a usable per-zone current sensor.

## GET /api/profile_exec: tc_noise
- `tc_noise` (integer, present only when non-zero, public like the rest of the monitoring keys): TCNOISE, advice only. Bit n (value 1 << n) = zone n+1's RAW thermocouple reading steps when that zone's OWN heater switches (a two-level offset: the reading jumps within one sample and stays flat). Rule (`control/tc_noise_detect.h`): around each own relay edge the mean of the raw reading in the 6 s before it is compared with the mean 6 to 14 s after it, minus the trend before it; a step of at least the zone's limit (3 C, or four times its fastest healthy rise per 10 s: the larger of its configured max ramp and the rise it was measured to make, the measured part expiring after 30 min, counting at most twice the max ramp when one is set, and never learned with the heater off, within 11 s of an own edge, or for 10 min after a fall faster than cooling) with the edge's sign (or consistently the opposite sign) is an event; three events inside 30 minutes latch the zone, unless isolated jumps away from the edges are as frequent as the events, or the reading also steps at another zone's edges alone (the veto). An edge is evaluated only when each side has two readings (the settling time of 6 s excluded): an edge needs about 8 s of the new level and 7 s of the old one: an on or off time under about 7 s is not evaluated at either of its edges (the detector is blind there; it neither warns nor claims a fault it did not measure). The old single-zone relay autotune has no detector and no `tc_disturbed` flag; only the all-zones autotune (and the executor during the run) does. The latch lasts for the firing and clears at the next start; a resume after a power loss also starts the sampling again and clears the latch of the earlier run (the zones are reset at the start). The latch of the autotune's relay phase is carried into the same bit (live, not only in the result flag). Bits 4 to 6 of `tc_fall_mask`; the key `tc_fall` is that field masked to its low 4 bits.
- The all-zones autotune result carries the per-zone flag name `tc_disturbed` (`az_result[].flag_names`) for a zone whose detector latched during the run: informational, it refuses nothing and changes nothing that is stored; the result text says the numbers of that zone may be wrong because its thermocouple was disturbed.

## GET /api/zones: kiln_volume_l
- `kiln_volume_l` (number, liters, one decimal): the kiln's inside volume the owner entered in the setup wizard or on the Zones page. `0` means
  not entered. It is stored in tenths of a liter (`kiln_volume_dl` in the zones config, version 30), always liters on the wire whatever the display unit
  (the pages convert to cubic feet and inches for Fahrenheit). `POST /api/zones` takes the same key: omitted or blank keeps the stored value, `0` clears it,
  `1` to `5000` sets it, anything else is a 400. It is optional: it never blocks a start and is not a readiness item. Autotune reads it only to decide
  whether a very small, fast kiln needs the short-pulse first heat (`docs/AUTOTUNE_ALL_ZONES.md`, wizsize). The backup carries it as `kiln_volume_l`
  (absent in older backups: the stored value is left alone).

## GET /api/autotune: az_flag_names dwell_last_hour (ATDWELL-A)
- `az_flag_names` can name `dwell_last_hour` (flag `0x8000000` in `az_flags`): the all-zones autotune accepted the hold on its last 60 minutes after at least 120 minutes of hold, because the earlier part of the hold was disturbed. It only occurs with two or more tuned zones; a one-zone kiln never sets it (it keeps the earlier stop rule). The zones page shows it as "hold accepted on its last 60 minutes".

## GET /api/autotune: az_dwell_max_left_s, az_relay_need_s (ATDWELL-A)
- In the all-zones autotune hold (dwell) `GET /api/autotune` (admin only) carries `az_dwell_max_left_s` (seconds to the latest end of the hold: the 4 h limit counted in 10 s samples, or the 16 h run cap if that comes first) and `az_relay_need_s` (the testing time the engine predicts, the flat 3600 s when it cannot predict); both are 0 outside the hold. `est_remaining_s` in the hold is the wait to the next possible end of the hold plus `az_relay_need_s`, so it is the EARLIEST end, not a promise: the LCD bar and the cost card use the latest end (hold limit plus testing, clamped to the 16 h cap), the zones page says "at least ... at most about". The same two figures are PUBLIC as `at_hold_max_left_s` and `at_relay_need_s` in `GET /api/profile_exec` (written by the same writer, `dashboard_json_format_exec_status`, right after `zone_blocked_mask`; 0 outside the hold and for every other profile), and `remaining_s` of profile 255 is the earliest end, so a logged-out viewer gets exactly the sentence the admin gets: "Holding until the heat settles. The hold ends by about 4:24 AM at the latest, then about 1 h 15 min of testing." Both ends are clamped to the 16 h cap (57600 s minus elapsed); when the testing does not fit before it the sentence says it is skipped. Missed samples can make the hold end a couple of minutes after the figure, hence "about". No new route.
