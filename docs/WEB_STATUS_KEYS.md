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
  nothing that reads it needs the compensated value, see ROADMAP). New columns at the END of each row, after `zone_mask`: `z0_lead_c,z1_lead_c,z2_lead_c`
  (degC, 2 decimals, `nan` with an invalid reading). Controller value = `z<N>_actual_c + z<N>_lead_c`. The web graph and the LCD graph plot the measured column.
  A CSV from older firmware has no lead columns and its `z<N>_actual_c` is the compensated value.
- Durable firing trace (`GET /api/firing_trace?id=N`): file format FTR3, 26 B per sample (was 20). `z<N>_temp_c` is the measured temperature; `z0_lead_c,z1_lead_c,z2_lead_c`
  are appended after `segment` (2 decimals, empty when the zone was inactive). Response header `X-Firing-Temp-Kind: measured`, and `temp_kind` in the list JSON.
  Files written before FTR3 (FTR2, still readable) export the temperatures as they were stored, i.e. the compensated value; their lead columns are EMPTY (unknown) and
  `X-Firing-Temp-Kind: compensated` / `"temp_kind":"compensated"` says so. Do not mix the two kinds in one plot without checking it.
- Still the controller's (compensated) value, and labelled so on the page: firing statistics (Firing quality table on the Zones page) and the run-quality headline.
- Start refusal after a safety trip (web start, LCD "Cannot Start", readiness gate, resume): `the safety processor tripped (<trip names>). Fix the cause, then press Clear Trip on the Safety page (admin login needed)`
  S7 says release the E-stop first; S9 says remove power at the breaker (not clearable); config-corrupt/self-test say power-cycle the safety processor.
