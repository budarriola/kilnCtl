# Real-executor harness (sim_realexec)

## What it is
`firmware/KilnFW/App/test/sim_realexec.c` fires a profile on the simulated plant by running the REAL `profile_executor_run()` and the REAL
`executor_task_entry()`, one iteration per simulated second. It `#include`s `test_profile_executor_prestart.c` with `main` renamed (the trick
`test_profile_executor_store_link.c` uses), so every stub of that test is inherited. No production file is edited. Own executable
(`kilnctl_host_tests_sim_realexec.exe`), built by a derived step in `build_host_tests.ps1` (it throws if the derivation from the prestart
build command stops matching).

Per simulated second: tick stub and `hal_time` +1000 ms; the plant's quantised readings go into the canned `MAX31856_read_all()` data (zone 1
through the J7 provider, peer protocol 20); one executor iteration; read `s_exec.zones[z].relay_commanded_on` (the post-gate state); 0.5 s
relay lag; `sim_kiln_step`; then the CT currents (relay state x 14 A x element fraction) go to the stubbed safety link, and the Pico guards
(`SaftyFW/src/safety_guards.c`, linked) tick once at 1 Hz on the same second's inputs. A Pico trip ends the run FAULTED (K4 open) and is printed
as `Pico S<n>`. `RX_NOCT=1` / `RX_NOPICO=1` switch these off.

Plant: owner_real (tube, tau 60 declared, noise 0.3 C, power divided by the CT rise at 1105 C), as `firing()` in sim_tube_study.c.
Scoring: true sensor node S heat work, the tube study's cone scorer (copied; keep in step), signed cone offset at the end of the hold.
**Zone order everywhere: 0 bottom, 1 middle (J7), 2 top.**

## Inputs
- Default (no `RX_*` variable): the self-check: four pinned rows with fixed gains (c6h10, brtf6nom, brtf6slow, dead600; hours +-0.05 h, cone +-0.05, trip time +-20 s, finish and no trip checked; brtf6slow pins a finish at 10.043 h with no trip at the pinned gains since g4below (other gains can still end in a guard 1 false trip, KNOWN_ISSUES), before it pinned the guard 4 false drift trip at 18122 s), assertions that the executor reads exactly the published reading every second (no one-second delay), the 60 s window stagger (zone 1 and 2 first on-edges at fixed phases), that the CT feed and the Pico model are in the loop (guard 3 evidence latched, one Pico tick per second, a direct S1 trip), and the BRTF6 start-gate refusal at 300 C/h; exit 1 on a miss; it refuses to run with `RX_NOCT`, `RX_NOPICO`, `RX_NODRDY` or `RX_MAX_RAMP` set. The
  host-test tier runs it. `RX_USAGE=1` prints the usage.
- `RX_ROW` = `c6h10 | c6h0 | brtf6slow | brtf6nom | dead600 | tcstep600`: the phase 1 rows (fixed gains `RX_KP`, `RX_TI_S`, no model).
- `RX_FILE=<file>` + `RX_PROF=<idx>`: the RXPLANT / RXZ / RXPROF lines `KILN_TUBE_PART=rehearse` prints (per zone kp, ki, kd, d filter, range,
  FF model k/tau/dead, loss model alpha/beta/Tamb/range, fit context). Both harnesses then fire the same plant with the same stored values.
  Mirror side: `KILN_TUBE_PART=rehearse KILN_TUBE_CT=1 KILN_OWNERREAL_VARIANTS=<0 nominal|1 fast|2 slow> [KILN_TUBE_CTOT=33000 for x1.5] KILN_REH_ROWS=B`.
- Others: `RX_FAULT=dead|tcstep|open` (open = open-circuit reading, NaN with the MAX31856 OPEN fault bit and the Pico's OPEN bit; `RX_FAULT_DUR=<s>` ends it, default permanent; any other RX_FAULT value is refused; rtlimit was removed 2026-12-22 (no ride-through cap): a permanent open of one zone no longer stops the run at 918 s, it rides through to the end (the 918 s result of 2026-12-21 is historical); 300 s and 600 s dropouts finish; zone selected by `RX_FAULT_ZONE`) (top zone at `RX_FAULT_AT` true C, default 600), `RX_VARIANT`, `RX_J7=0`, `RX_WITNESS=1`, `RX_MAX_H`,
  `RX_PHASE=1` (endrule4: one `PHASE` line per segment change and at the heating-end request, with every zone's heat work as a fraction of the whole plan and as a cone offset against the whole plan and the tail plan; the change-detection statics reset at the start of every firing; `WZRCOMMIT` lines at every release / heating-end request with segment, dwelling flag, reason, E and S), `RX_TL=<s>` (true S timeline after the fault), `RX_DUMP=t0,t1`, `RX_QUIET=1`, `RX_CTDBG=1`.
- `RX_EST=1|2|3|4` (with `RX_FAULT=open`; `RX_EST_N` = minutes of trailing mean, default 10): the rtclosed study switches (docs/sim/RTCLOSED_STUDY.md), sim only: 1/2 publish a neighbour-based estimate as the dead zone's reading, 3/4 drive its relay at a learned duty ratio. Default off.
- Study switches (default off, the self-check refuses them; docs/sim/STEPFAULT_STUDY.md): `RX_STEP_C=<C>` size and sign of the `RX_FAULT=tcstep` step (default -200), `RX_STEP_DUR=<s>` ends the step after that long (a spike that returns), `RX_STEP_FALL_S=<s>` / `RX_STEP_REC_S=<s>` make it arrive linearly over that time and recover linearly over the second time (a lid opening), `RX_STEP_ALL=1` puts the step on EVERY zone (a lid left open); the run prints `TCSTEP zone N notice at ...` when the tcstep notice latches, `RX_TRACE=<csv>` one CSV row per 10 s (setpoint, segment, dwell, lock, gate, stretch, arrival wait, ride-through flags, readings, true S, duty, CT, lead back-off), `RX_WEAK_FRAC=<f>` with `RX_WEAK_ZONE` (default 2) a weaker element from the start, `RX_NOMODEL=<mask>` / `RX_NOLOSS=<mask>` (bit 0 bottom, 1 middle, 2 top) drop the stored FF model and loss model / only the loss model, `RX_NORAMP=1` ramp assist off.
- Stuckhold study switches (default off, the self-check refuses them; docs/sim/STUCKHOLD_STUDY.md): `RX_TRACE2=<csv>` one row per 10 s with what a peer-duty detector would read (seg, dwelling, state, setpoint, injected flag, per zone: the reading the executor sees, commanded setpoint, mean PID duty, mean post-gate relay duty, mean CT current, model hold duty `(csp - ambient) / K(csp)` or -1, ride-through flag, true node temperature); `RX_RT_AT=<s>` [`RX_RT_ZONE`, default `RX_FAULT_ZONE`] PROTOTYPE of a response, not production: at that simulated second the zone goes into ride-through via `ridethru_try_enter()` and is latched there (`rt_latched`), printed as `RT_FORCED`; `RX_FAULT_DELAY_S=<s>` with `RX_FAULT_HOLD=1` injects the fault that many seconds after the peak hold starts (default 0 = at its first second, as before); `RX_NOISE_C=<p2p C>` replaces the 0.3 C sensor noise; `RX_SUPPLY_AMP=<f>` [`RX_SUPPLY_SEED`] turns on the plant's mains random walk (std f after one hour, clamped +-2f), which the harness otherwise does not have. `RX_FAULT_T=<s>` injects the fault at that simulated second instead of at `RX_FAULT_AT` or the peak hold (default off; takes precedence over `RX_FAULT_HOLD`; the self-check refuses it). The finished-short adversarial rows (K4 open or a dead element a set number of seconds before the trip) use it. `RX_FAULT=nstuck` (reading sticks at setpoint minus `RX_STUCK_BELOW_C`, +-0.3 C noise), `RX_FAULT=weak` with `RX_FAULT_FRAC` and `RX_FAULT_HOLD` are older switches the study uses with the new delay.
One firing per process for the file-driven mode; the self-check runs five in one process (the fifth, brtf6slow with the thermal mass x1.1, pins the finshort end: DONE, weak_release reason 4, 0 trips, relays off, second 34525 +-20; a run that ends this way prints `FINSHORT guard 4 drift end (finished short, no trip) zone N at S s`).
- c10weak study switches (default off, the self-check refuses them; docs/sim/C10WEAK_STUDY.md): `RX_STRETCH_PCT=<pct>` the ramp assist stretch limit (setting `stretch_max_pct`, production default 100; the harness used to hard-code 100). `C10W_BO=<C>` (lead back-off size, production 10), `C10W_CAP=<cone>` (lead cap, production 0.30), `C10W_EBIAS=<cone>` (subtracted from the forecast E, production 0), `C10W_TOPHOLD_MIN=<min>` (the weak zones' setpoint is held at the pre-end shared target for that many minutes after a rule end into a rate-controlled cool) are PROTOTYPES: they need a build with `docs/sim/data/c10weak_proto.patch.txt` applied to the executor sources (the patch turns the two constants into the variables `c10w_bo_c` / `c10w_cap`, defined unconditionally in sim_realexec.c with the production values, and adds the bias and the hold). In an unpatched build the harness refuses them (exit 2, "need a prototype build"). The patch changes no production behaviour at the defaults: the 48-row matrix of a patched build with no switch set is identical to the unpatched one (checked, `docs/sim/data/c10weak_baseline.csv`). Never commit the patch applied.
- capg4 study switches (default off, the self-check refuses them; docs/sim/CAPG4_STUDY.md): `RX_G4DBG=<t0>,<t1>` one `G4DBG` line per zone every 10 s in the window (reading, the zone's own commanded setpoint the guard sees, error, the executor's actual, guard 4 settled / in-band flags, the sustained-excursion clock, below-band relief flag, previous-tick-at-rail flag, relief period clock, judged / current-seen flags, duty, CT current, ramp-lock lagging mask, dwelling flag, lead back-off); `RX_G4PEAK=1` prints `G4PEAK bot/mid/top` at the end: the largest guard 4 clock each zone reached, and the largest while below-band relief was NOT running (600 s trips); `RX_SEED=<n>` the reading-noise seed (default 0x1234567); `RX_START_Z_OFF=<a>,<b>,<c>` adds a start offset in C per zone, not on the ok4 plants; `RX_START_C=<C>` every plant node starts at that temperature; `RX_CTOT_X=<f>` thermal mass times f (after the variant and the RX_FILE value). With `RX_PHASE=1` every `WZRCOMMIT` line is followed by a `WZRCAP` line (hold-back time before the release, the stretch budget `cap_s` = planned lower bound x stretch percent, stretch total, arrival wait). `CAPG4_MODE=<mask>` (1 / 8 cap the target at every unreleased zone's guard 4 limit after a release, 2 guard 4 below-band relief ignores the fall after a release, 4 relief needs a rise of 0 instead of 6 C) is a PROTOTYPE: it needs a build with `docs/sim/data/capg4_proto.patch.txt` applied on top of the c10weak patch (the patch defines `CAPG4_PROTO`; `capg4_mode` is defined in sim_realexec.c, 0 = production); an unpatched build refuses it (exit 2). Never commit the patch applied.
- g4climb study switch (default off, the self-check refuses it; docs/sim/G4FOLLOW_STUDY.md section 12): `RX_LOSS_X=<f>` every zone's heat loss times f; with `RX_CTOT_X=f` and `RX_PWR_X=f` it is a geometrically smaller kiln (the small-kiln rows). The candidate fixes of that study need a build with `docs/sim/data/g4climb/g4climb_proto.patch.txt` applied (`RX_G4CLIMB=1|2|4`); never commit the patch applied. Drivers: `docs/sim/data/g4climb/g4climb_rows.py`, `g4climb_at.py`, `g4climb_tab.py`.

- COLDDRIVE study switches (default off, the self-check refuses them; docs/sim/COLDDRIVE_STUDY.md): `RX_TRACE3=<csv>` one row per SECOND and zone (`t,z,rate_ch,reading,node,p,i,d,ff,pidduty,duty,sp,elem,ware`, the last two (CANDLE-OVER) the element-side node E and the soak mass L: the executor's own P / I / D / FF terms, the PID duty before the heater window, the relay state, the shared setpoint); `RX_SHEATH_S=<s>` the declared sheath lag setting of every zone (harness default 60; 0 = compensation off, the production default). Drivers: `docs/sim/data/colddrive/cd_run.py` (2 h survey), `cd_gate.py` (whole firings and weld rows).

## CORRECTION (phase 1 text withdrawn)
The first version said "the real executor stretches the 316 C/h ramp and the mirror does not". That was an artifact: the prestart stub
`g_stub_ramp_assist_enabled` defaults to FALSE, so every phase 1 real run had ramp assist (stretch, dwell credit, arrival gate, weak-zone
release) OFF. `rx_configure_zones` now sets it true (stretch max 100 pct), the production default (`ramp_assist_cfg.c:90`, ON since 2026-11-19).

## Settings the stubs default differently from a wizard-configured 3-zone kiln
Weak-zone release has no setting of its own: `profile_executor.c:1599` calls `weak_release_exec_tick` with `stretch_on = ramp_assist_cfg_enabled()`,
so it follows ramp assist (on). Its mask stays 0 on C10COOL / C10RPL in BOTH harnesses (no cone-set data in the executor yet, WP7).

| stub getter (prestart.c) | stub default | production | handling |
|---|---|---|---|
| `ramp_assist_cfg_enabled` | false | true (default ON) | set true by the harness |
| `zones_config_get_max_ramp` | 0, returns false | wizard value: NO default, the user types it (setup_wizard_page.html:2961-2964, 0 = NOT SET refuses a start); the owner kiln has 300 (AUTOTUNE_ALL_ZONES.md:1607) | harness 300 (`RXPLANT maxramp`, `RX_MAX_RAMP`); the start gate (profile_executor_run.c:705-740) then refuses over-rate profiles, reported as a START_REFUSED result |
| `zone_model_at` (K(T)) | passthrough, T ignored | `zone_cfg_model_at` (zones_config_json.h:1021) scales K and tau to T with the loss model | the stub now builds a `zone_cfg_t` from the stubbed model, loss, fit and max-temp values and calls the production inline; loss source 0 stays bit-identical (prestart 62046 checks unchanged) |
| thermo bus `drdy_provider`, `s_exec.safety` | none; handle set only with CT, after start | DRDY provider installed, link handle set | both set before `profile_executor_run`; `RX_NODRDY=1` = the Pico not ready |
| witness segment | none | none for a plain start: set up only by the live page POST (`profiles_live_witness_http.c:515`) | off in both harnesses; `RX_WITNESS=1` turns it on in both (the mirror's rxcmp row used to turn it on for hold-10 rows by itself) |
| `zones_config_get_pid`, `get_model`, `get_loss_model`, `get_model_fit_context` | unset | stored by an autotune accept | file-driven (RXZ) |
| `zones_config_get_ct_mask`, `safety_cfg_store_get_by_index` (CT params), `get_normal_current` | none | CT installed and calibrated | harness sets one CT per zone, 3 A presence, 14 A normal |
| `safety_link_get_status().current_a` | 0 | CT reading | fed from the plant (new stub `g_stub_ct_a`) |
| `zones_config_get_coupling` | present, zeros | measured or absent | harness sets absent |
| `zones_config_get_heater_cfg` | false | stored 60000/10000/2000 | executor falls back to `HEATER_WINDOW_MS` |
| `get_guard_thresholds`, `get_executor_thresholds`, `get_cross_zone_delta`, `get_sanity_rate`, `get_approach_rate_cap` | false / 0 | stored or default | executor built-in defaults; guard 8 (cross-zone) is NOT enabled, the mirror enables 150 C / 1800 s |
| `get_error_band_c`, `get_rate_band_c_per_s`, `get_progress_band_c`, `get_ease_off_window_mult`, hyst, min on/off | 0 means default | defaults | same |
| `get_fuzzy_strength_pct` | absent | no autotune writes it; read only in PID_FUZZY control mode | harness runs PID mode: not read (not a limit) |
| `get_adaptive_tune_enabled` | false | per zone | not read by the executor |

Rerun of table B right after the CT and Pico feeds were added (6 plants x 14 profiles, earlier in this work): no ROW, RESULT or TRIP line changed. The later rerun of this round (hold-end rule, DRDY, 300 C/h gate) changed 9 of 84, see Results.

## Start gate at the wizard's max ramp (profile_executor_run.c:705-740)
The gate walks every segment with `ramp_c_per_hr > 0` against every participating zone's `max_ramp_c_per_hr` and refuses when `rate > ceiling`
(:715). It does NOT look at the direction, so a FALLING segment programmed faster than the ceiling is refused the same way; a rate of 0 is skipped
(jump / free cool). Text the user gets, ceiling 300, unit C: `segment 1: ramp rate 316.0 C/hr exceeds zone 0's current 300.0 C/hr ceiling`
(the segment number is 1-based, the zone number is 0-based as printed; rates are converted to the selected unit, :732-735). A ceiling of 0 gives
`zone N has no ramp ceiling configured (max_ramp_c_per_hr is 0) -- commission the zone in Settings > Zones before firing it`.
The wizard has no default max ramp: step 6 asks for it, "0 = NOT SET" (setup_wizard_page.html:2961-2964); the owner kiln stores 300.
Built-in profiles (profiles_builtin_table.inc, 28 in all) refused at a 300 C/h ceiling: 19 of 28, checked segment by segment.
- Refused by a HEATING segment (13): 03DSFF 666, FSCGB1 999, FSCG1 / FSCGCL / FSCGWM / FSCRGL / FSHP1 / FSHP3 / FSNM5 500 (the crystal family has a 500 C/h
  heating ramp as well as its fast cool), PLC6CR 398, MDDCL 388, BRTF05 316 and BRTF6 316 (the fast glaze cone 5 and cone 6, 316 C/h on the first ramp).
- Refused ONLY by a COOLING (falling) segment (6): 04DSDH 555, C6IRED 555, C04PLTP 500, C5DHSC 500, C6DHSC 500, PLC6DS 500.
Not refused at 300: the other 9, including C10RPL (the only built-in cone 10). So the built-in fast glaze cone 6 (BRTF6, 316 C/h) can NOT start on the
owner kiln at its stored 300 C/h; it starts when the ceiling is raised to 316 or more. A cool faster than the ceiling is refused the same way
(a rate of 0 is a free cool and is skipped by the gate). The mirror does not run this gate (its `s_max_ramp` only drives the autotune ramp), so the
rehearsal's BRTF6 rows run in the mirror but are refused by production on a 300 C/h kiln.
The self-check pins this (BRTF6 refused at 300, text checked). `RX_MAX_RAMP=1000` lifts the gate to compare firings.

## Settings and timing notes
- Witness: a plain start (web page or API) never sets up a witness segment; only the live page's cone-placement POST does
  (`profiles_live_witness_http.c:515` `wit_setup` -> `profile_executor_witness_setup`). Both harnesses now default to NO witness; `RX_WITNESS=1`
  turns it on in both (the mirror's rxcmp rows needed `RX_WITNESS=1` too; before, they set it for hold-10 rows on their own).
- Relay lag: the 0.5 s lag rounds to one full 1 s tick in `sim_relay_lag_step` (`(int)(lag_s/dt_s + 0.5)` = 1, sim_plant.c:1371), for both
  harnesses (the mirror calls it with `relay_lag_s` 0.5, dt 1, sim_firing_eval.c:135, :955). Same timing, nothing to align.
- RXZ lines print dtau, b, range and derive for the record only: they are not applied; the executor derives its own D filter, b and PID range from the
  model at start. A file without `RXPLANT`, with duplicate `RXPLANT` / `RXZ` / `RXPROF` lines, or with `n` outside 1..8 is an error.
  `RX_VARIANT` / `RX_MAX_RAMP` print a line when they override the file.
- Hold end (scoring): the LAST segment becoming current with a target below the one before it (a final cool), as the mirror (cool_t0,
  sim_tube_study.c about 1381) and `wt_plan_f`; before, the first lower-target segment ended the hold, which dropped the 30-minute 1280 C hold of C10RPL.
  The two ends differ only for a plan whose last segment is lower than the one before but still heats (a final soak with a dwell): the rehearsal profiles end in a cool of rate 0 or a fast drop, so they agree, but four built-ins end that way (C6IRED, FSCGCL, FSNM5, PLC6DS: last segment below the previous with a 10-120 min dwell); for those this harness scores at the START of that soak (as the mirror) and `wt_plan_f` was not compared. None of them is in table B.

## Results
Gains in every row below: `RX_FILE` rows use the autotune gains and model of the file (variant 0 unless a plant is named); the `RX_ROW` and self-check
rows use the fixed gains kp 0.02 per C, Ti 900 s, no model.
- BRTF6 guard 4 (bottom zone) trips in the real executor on the same four plants as the mirror (slow x1 5.178 h, nominal/fast/slow x1.5
  5.044 / 5.078 / 5.016 h; mirror 5.29 / 5.05 / 5.08 / 5.02 h), with the gate lifted (production at 300 C/h refuses BRTF6 before this).
  Guard 1 on C10COOL (18.609 h) and C10RPL (31.023 h) on slow x1 (mirror 18.62 h and 30.74 h): the run fault is on the top zone (zone 2), the other
  zones carry the abort copy.
- Table B was rerun after this round: of 84 rows only 9 changed by more than 0.1 cone or 0.1 h, see the report; the C10RPL rows now score the 1280 C hold
  (nominal x1 30.001 h, +0.00 cone, mirror 29.94 h +0.01).
- Permanent -200 C on the top zone, h10 cone 6, nominal x1, autotune gains of variant 0 (RX_FILE R_0_1 profile 11): ride-through entered, the run
  FINISHES at 9.338 h, top zone true peak 1293 C (+4.87 cone), bottom and middle +0.33 / +0.36. No Pico trip. Dead element on the top zone at 600 C
  with the same gains: guard 4 on all zones at 4.071 h, the run ends FAULTED. With the default fixed gains (no model) the dead element trips guard 1
  at 4.009 h (self-check pin).
- A -200 C step on the J7 middle zone (RX_FAULT_ZONE=1) is not an invalid reading: no ride-through, guard 4 faults at 4.006 h with or without the
  DRDY provider. A J7 open-circuit (invalid) reading is not injected by this harness.

### Fixed gains, no model, -200 C step on the top zone at 600 C, 48 h cap
(`RX_ROW=tcstep600 RX_MAX_H=48 RX_TL=3600`; zone order bottom/mid/top; true S and duty per zone.) It FINISHES, at 17.077 h, with the top zone at about 788 C
(-9 cone, no heat work); the earlier "never finishes in 12 h" was the 12 h cap of the default run (the firing is still running at 12 h).
| hours after the step | phase / setpoint | true S bot/mid/top | duty bot/mid/top | notes |
|---|---|---|---|---|
| 0 | seg 0 ramp, 594 | 594/595/600 | 0.64/0.36/0.47 | step: top reads 390 |
| 1 | seg 0, 744 | 744/741/534 | 0.79/0.59/0.00 | top in ride-through (rt), duty 0 |
| 2 | seg 0, 894 | 894/892/553 | 0.87/0.79/0.00 | |
| 3 | seg 0, 1044 | 1043/1038/604 | 0.96/0.96/0.00 | |
| 4 | seg 1, 1119, lock held | 1090/1093/657 | 0.69/0.92/0.00 | ramp lock stretches the ramp (stretch 807 s) |
| 5 | seg 1, 1136, lock | 1097/1108/692 | 0.54/0.84/0.00 | stretch 3529 s |
| 6 | seg 1, 1151, lock | 1112/1123/716 | 0.55/0.84/0.00 | stretch 6266 s |
| 7 | seg 1, 1167, lock | 1127/1140/735 | 0.57/0.86/0.00 | |
| 8 | seg 1, 1183, lock | 1143/1157/750 | 0.60/0.87/0.00 | |
| 9 | seg 1, 1198, lock | 1171/1174/762 | 0.60/0.89/0.00 | |
| 10 | seg 1, 1210, lock | 1171/1180/773 | 0.58/0.89/0.00 | stretch 17910 s |
| 11 | seg 1 dwell, 1213 | 1176/1174/780 | 0.58/0.88/0.00 | arrival gate waits (778 s) |
| 12 | dwell | 1173/1189/785 | 0.55/0.88/0.00 | gate wait 1426 s |
| 13 | dwell | 1173/1189/787 | 0.56/0.87/0.00 | gate wait 2126 s; the run ends 4 h later |
Why duty 0: a zone in ride-through copies its neighbour's duty scaled by the ratio of the two zones' model hold duties (`rt_u_hold`,
profile_executor_ridethru.c:151-162); with no stored model (K, tau, L all > 0 required) there is no ratio and the zone gets duty 0, "never a 1:1 copy"
(:161; log "heat off (no model)", :169). Why it never ends sooner: the ramp-lock stretch and the dwell arrival gate wait for every driving zone to
arrive; the ride-through zone is excluded from the gate (profile_executor_ramp_assist.c:~870, `rt_active`), but the stretched ramp (lock) is
held (ramp lock 7.57 h in this run; which zone holds it was not traced, the bottom zone lags at most 43 C). What ends it: `arrival_gate_waits` (profile_executor_ramp_assist.c:737-744) stops waiting
once `arrival_wait_s + stretch_total_s >= 2 x budget_s` (budget = planned lower bound x stretch_max_pct/100, :710-730), here 18643 s stretch + 2328 s
gate wait; then the 10 minute hold runs and the firing ends DONE at 17.077 h. So the cap is the 2 x plan rule of ramp assist, not a firing time limit.
User-visible meanwhile (from state, not from the pages): state RUNNING, no fault, no trip, the top zone flagged as in ride-through, its reading
falling 390 to 585 C against a setpoint of 1213 C; I did not trace the dashboard text. A firing that finishes DONE with one zone 9 cones short and
no fault or warning raised by the executor is a finding on its own.

## Limits
- One kiln model (owner_real, three zones, J7 as zone 1); the Pico gets `tc_lead_c` 0 where the mirror feeds the sheath lead.
- Pico input is the mirror's, simplified: no `zone_proven_count` / proof counters, `zone_ct_channel_valid` unset, no link loss. A Pico trip ends the
  run; there is no count mode.
- The executor watchdog task is not ticked (the K4-closed timer is the exception: `exec_k4_timer_tick` runs every simulated second, so the relay-on-no-current notice can fire here; `RX_START_C` now also sets the plant's ok4 nodes). It also carries the 30 s link-silence abort, the Pico-TRIPPED run abort, the PC-link abort, the heat_enable
  Pico state and reboot hold, and the K4-closed timer (profile_executor.c about 3057-3375), so none of those can fire here. The stubbed link status always
  reports flags 0: K4 is never seen closed and E-stop never seen, so the "relay on, no current" notice (profile_executor.c about 522) cannot appear even on
  dead-element rows; the stub never reports a Pico trip back to the executor (the harness stops the loop instead).
- The CT is the relay state times 14 A; no mains sag, no per-zone current spread; weld faults are not injected (only dead element and -200 C step).
- No coupling matrix, no cross-zone guard 8 (the mirror enables it), no witness segment unless `RX_WITNESS=1`; no invalid (open-circuit) J7 reading.
- Executor statics are not reset between firings: one process per row except for the built-in self-check.
