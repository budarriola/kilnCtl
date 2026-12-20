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
`z<N>_actual_c` in the history CSV (and `z<N>_temp_c` in the firing trace) is still the controller's lag-compensated temperature. Storing measured plus lead is a ROADMAP follow-up.
