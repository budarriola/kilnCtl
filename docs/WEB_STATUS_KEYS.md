# Dashboard status keys that are easy to misread

Only the keys that have been misread. Temperatures are always degrees C on the wire; the page converts.

## GET /api/status: trip state
- `safety_tripped` (bool): a trip is latched NOW. Same predicate as the start gate
  (`relay_authority_pico_tripped()`: DIAG state TRIPPED, or a TRIP_EVENT newer than the last DIAG). false when the link never answered.
- `trip_reason`, `trip_event_age_ms`, `trip_reason_words`, `trip_*`: the LAST trip record. It outlives the trip, so
  it is not evidence that a trip is active. The safety page titles it `TRIPPED` when `safety_tripped` is true and
  `Last trip (cleared)` when false (old firmware without the key: `Last trip (Frame D)`).
- `diag_state` / `diag_trip_reason`, `safety_heating_enabled`, `heat_block_sources`: live state (DIAG / STATUS frames / the ESP's block mask).
- `safety_relay_energized` (null until known): the safety relay K4 is commanded closed now. There is no separate `k4_closed` key.
- `relays[n]` are the expander relays (`relays[4]` with relay numbering from 1 is expander R4, not K4).

## GET /api/profile_exec: zones[]
- `actual_c`: the lead-compensated reading the PID uses (equals the measured reading when no sheath-lag setting is on).
- `tc_lag_corr_cc` (int, centi-degC): the lead, `actual_c - measured`. The dashboard shows the MEASURED reading
  (`actual_c - tc_lag_corr_cc/100`) on zone tiles and the run card, plus a `lag +x` tag (a difference, in the selected unit)
  when the lead is 0.5 C or more. `/api/control` carries the same value as `tc_lag_corr_c` (float).
- `cooling_limited` (bool): a PID zone at duty 0 above its setpoint for the hold time, OR guard 4 reports the off zone above the band and
  cooling slower than programmed (`cool_exempt_now`, any control mode). The run card shows a non-latching "Cooling slower than programmed" notice.

## GET /api/history (graph, CSV)
`z<N>_actual_c` is the measured (calibrated, not lead-compensated) reading.
