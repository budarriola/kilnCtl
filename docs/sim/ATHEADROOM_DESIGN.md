# AT-HEADROOM: a stored, flagged result when the kiln cannot hold the stated level (design, not built)

Design only. No production file is changed by this commit. Host simulation only, no hardware. Inputs: `docs/sim/ATC6_STUDY.md` and its data (`data/atc6/`),
one new proxy row (`data/atheadroom/low_995_*`), a re-analysis of the AT-C6 timelines (`data/atheadroom/hr.py`, `fire.py`), and the engine code on this
worktree (detached at 2d442601b). Every number is a sim prediction on `ownerkiln`; above about 600 C that plant is extrapolation (four brackets).
Owner rules that bind it are listed in the task brief and are not repeated; where a rule decides a choice it is named.

## 0. What the data say (re-analysis, the basis of every rule below)

Per zone and per 10 to 20 min window of the AT-C6 timelines (sensor on, relief on, 1222.2 C stated), with u = mean delivered duty, r = slope of the reading,
k' = the zone's storage gain (C/s per unit duty; kp_use from the checkpoint is about 0.087 / 0.087 / 0.099 on nom, reconstructed from the last 10 min of ramp 1
against u_cp; the dwell-entry k' of the 910 C rows is 0.095 / 0.088 / 0.090):

1. **The per-zone "hold now" estimate u_i - r_i / k'_i does not see the problem.** On nom it stays at 0.79 to 0.81 for the bottom and top zones from 940 C to
   1100 C and only reaches 0.85 near 1200 C (both at the rail, climbing 1.05 to 1.2 C/min). During the common climb every neighbour is near full power and heats
   the lagging zone (plume share 0.317, radiation, convection); when the neighbours drop to their hold the lagging zone loses that heat. That is why the top zone
   pins at 1.00 at 1210 C in nom although its own estimate said 0.86. The production climb detector's metric is never above the measured duty for a rising reading,
   so it cannot fire either (it did not, in nom and low).
2. **The common-mode estimate U = mean_i (u_i - r_i / k'_i) is accurate.** It cancels the zone-to-zone exchange. nom: U = 0.619 at 947 C against the dwell's
   mean u_inf 0.616 at 947.7 C (`nom_947`); U = 0.849 at 1207 C against the settle's mean duty 0.87 at 1220 C. low: U = 0.780 at 1188 C against the settle mean
   0.777 at 1222 C.
3. **The split between zones comes from the checkpoint hold.** w_i = u_cp,i / mean(u_cp) (nom 1.23 / 0.46 / 1.30). The predicted hold of zone i at the current
   reading is P_i = w_i x U. It reads LOW against the later dwell by about 0.05: nom at 947.7 C predicts top 0.81, the dwell measured 0.850 (top share 1.38, not
   1.30); high at 931 C predicts 0.85 to 0.88, the dwell measured 0.923 (share 1.43 against 1.32). The checkpoint hold (55 min) has not finished moving duty to the
   lagging zone.
4. **The checkpoint judges at T_cp, so it cannot see this** (u_cp 0.79 at 919 C on nom; the oracle headroom level T* is 947.7 C).
5. **Settling is slow for a reason the 1.5 C band cannot fix.** On `nom_947` the bottom and top zones are stationary inside the band from about 32 400 s; the
   middle zone sits 4 to 6 C above it at duty 0.22 to 0.30 and falls by about 1 C/h (heated by its neighbours, slow bootstrap PI): the band is met only at 42 629 s,
   3 h 22 min after the hold. New proxy row `low_995` (low bracket stated at 995 C, the level rule 1 below picks on low, sensor and relief on): the zones are within
   2 to 6 C above the level and nearly flat from 9 h 30 min, the band is met at 12 h 18 min (settle 3 h 20 min), the dwell then runs 3 h 46 min to the 16 h cap,
   not soaked, every zone REFUSED [refused_not_soaked]. The hold duties over that dwell are 0.764 to 0.778 / 0.211 to 0.249 / 0.80 to 0.83: measured, but still
   drifting by 1 to 10 % over hours.

## 1. Headroom found while climbing (Q1)

### Rule HR-C (climb, two or more zones)
Inputs, all already in the workspace: the 10 min ring of each zone's reading, delivered and commanded duty (`cw_t`, `cw_d`, `cw_c`, `cw_h`), `kp_use[k]`,
`u_cp[k]`. Every sample in CLIMB (and on the final ramp of a run without a checkpoint), from `AZ_CLIMB_MIN_SAMPLES` (20 min) after the climb began:
- r_k = least-squares slope of the zone's 10 min reading (C/s), u_k = 10 min mean delivered duty, h_k = u_k - r_k / kp_use[k];
- U = mean_k h_k; P_k = (u_cp[k] / mean(u_cp)) x U; P = max_k P_k, zone z = argmax;
- judged only when: every zone has kp_use > 0 and a finite u_cp > 0 (else no judgement: the existing detectors stay in charge), no held (ride-through) sample in
  any zone's window (`cw_h`; a held reading is flat, r = 0, and would read as "no headroom"), and at least one zone's 10 min mean COMMANDED duty is at or over
  `AAZ_SAT_DUTY` 0.95 (a kiln with headroom tracks its ramp below the rail and is never judged);
- fires when P >= `AZ_HR_COMMON_DUTY` = 0.80 for `AZ_HR_SUSTAIN_SAMPLES` = 60 samples (10 min) in a row; a sample with no judgement leaves the count unchanged.
  0.80 is `AAZ_HEADROOM_DUTY` 0.85 less the measured under-prediction of the split (finding 3).
- firing: `fire_pending`, `t_fire_c` = zone z's last good reading (never above the nominal T_test), exactly as `az_climb_detect` does today; flags HR_FIRED plus a
  new informational run flag `AUTOTUNE_AZ_FLAG_HR_HEADROOM` 0x8000000u ("hr_headroom"), NOT in `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS` (the persisted layout
  fingerprint stays). A test lowered this way is the climb detector's lowering (owner: found by measurement while climbing, accepted like HR_FIRED).
- where: the pure arithmetic as `aaz_headroom_common()` in `autotune_allzones_ident.c` (host unit-testable), the window unrolling and the sustain count as
  `az_ws_climb_common()` in `autotune_engine_allzones_fit.c` next to `az_ws_climb_gone`, called from `az_climb_detect` (`autotune_engine_allzones.c:1144`) after the
  per-zone loop (OR with the existing detectors). State: one `uint16_t` counter in `az_ws_t` (PSRAM workspace): no DRAM.

One zone: U = h of the zone and w = 1, so P = u - r / k'; there is no coupling bias, the threshold is `AAZ_HEADROOM_DUTY` 0.85.
Without a checkpoint (no u_cp): the per-zone form max_k h_k at 0.85 (no split is known).

### Rule HR-R (ramp 1, before the checkpoint)
For a kiln that runs out of headroom below T_cp (asrun). Every sample of ramp 1 (not the candle) once every zone reads at least T_amb + 0.6 (T_cp - T_amb):
per-zone h_k = u_k - r_k / k'_cold,k (`gb[k].kprime_cold`, the only k' before the checkpoint); judged under the same held-sample and rail conditions; fires when a
zone AT THE RAIL has h_k >= 0.85 (`AAZ_HEADROOM_DUTY`, no margin: in ramp 1 the per-zone estimate matched the checkpoint on nom, 0.77 / 0.29 / 0.77 against u_cp
0.75 / 0.28 / 0.79) for 10 min. Firing: `profile_executor_at_hold_now(reading of that zone)`, then the checkpoint runs THERE: `t_cp_c` and `t_test_c` become that
level, ph = HOLD, the ramp-1 window is frozen (as `az_on_sample` does on entering the T_cp dwell). At `az_checkpoint_decide`, a run flagged
`AUTOTUNE_AZ_FLAG_HR_RAMP` 0x10000000u ("hr_ramp", informational) skips the climb: `az_enter_settle(w, t_test_c, true)` at the same level. The checkpoint hold
then supplies u_cp, kp_use, the hold tau and the two-point loss anchor exactly as now.

### When they fire on the four brackets (estimated from the AT-C6 timelines at 5 min resolution; `data/atheadroom/fire.py`)
| Bracket | Rule | Fires | Level (fired zone reading) | Oracle T* | Today |
|---|---|---|---|---|---|
| nom | HR-C | 8 h 35 min (k' 0.087 / 0.087 / 0.099) | about 950 C (top 950.3) | 947.7 | test_stop at 1222.2, 13 h 49 min |
| low | HR-C | 9 h 00 min | about 990 C (top 989.5) | 1011.8 | budget, reach stop at 14 h 30 min |
| high | none: the existing climb detector fires first, 8 h 42 min (20 min into the climb, when HR-C is first judged) | 931 C | 887.5 | the same, then not soaked |
| asrun | HR-R | 6 h 45 min to 7 h 00 min | about 820 to 830 C (top) | 830.9 | reach stop at 887 C, 9 h 58 min |

HR-R does not fire in ramp 1 of nom, low or high at 0.85 (it would at 0.80 on high at 879 C with k' 0.099, which is why HR-R has no margin).
Sensitivity to k' (the one input that matters): k' 20 % low moves the nom level from 950 to about 1000 C and low from 990 to 1043 C; 20 % high moves nom to 947 C
and low to 961 C. k' is a heat capacity, determined by the plant data up to 600 C; it does not depend on the extrapolated losses.

### Healthy kilns, one zone, tube lag
- **Healthy (e3q, m1):** a zone that tracks its ramp below 0.95 commanded is never judged; a kiln at the rail with real headroom has U x w well under 0.80
  (its hold at T_test is under about 0.7). The risk is a kiln whose true hold at the stated level is 0.80 to 0.85, which HR-C lowers by up to about 40 C. That is
  a measurement item with a hard gate (section 6): no e3q or m1 row whose dev run ends at its stated or nominal T_test may change its T_test by more than 0.5 C
  unless the true maximum hold at dev's T_test is over 0.85; if any does, the builder sets `AZ_HR_COMMON_DUTY` to 0.85 and re-runs (nom then fires at about
  985 C, low at about 1040 C, top hold there about 0.89).
- **One zone:** HR-C at 0.85 is exactly the (i) detector on k'_ramp, which the grey-box detector replaced; on a big one-zone kiln the grey-box metric can stay under
  the duty while the zone pins (finding 1), so HR-C restores a rail-and-rate test. The ownerkiln one-zone mapping is a harness artefact (OWNERKILN_MODEL.md);
  the gate uses `size_1h_1z_b20` and `size_20min_1z` and, if it exists by then, a large one-zone preset (section 6).
- **Tube lag** (15 min at 100 C, 2.5 min at 600 C): a steady climb's slope is not biased by a lag, only its start is (the duty rises before the reading). Both rules
  start late (HR-C 20 min into the climb, HR-R above 0.6 of the way to T_cp, where the lag is under about 5 min) and need 10 min sustained. A held reading
  never counts (finding: a flat held window at the rail would read as h = 1.0).

## 2. Zones that cannot share a level (Q2)
Not a per-zone level (the middle zone is held up by its neighbours; R1 of AT-C6, a lower level after test_stop, ended on pinned_low with the middle heater off) and
not "lower until all regulate" after the fact (R1 again). Rule 1 prevents the 9 C / 12 C spreads at cone 6; what remains is finding 5, a zone a few degrees
above the level, flat, with its heater still working. Rule **WS (wide settle)**, in `az_settle_sample` after `az_ws_band_step`:
- for `AZ_WS_SAMPLES` = 180 samples (30 min) in a row, every zone: |5 min mean reading - T_test| <= max(2 x `AZ_BAND_C`, 0.01 x (T_test - T_amb)) (3.0 C floor;
  9.4 C at 950 C, 12.1 C at 1222 C); |30 min least-squares slope| <= `AZ_PIN_SLOPE_C_MIN` 0.05 C/min; 10 min mean commanded duty strictly between
  `AZ_LOW_PIN_DUTY` 0.01 and `AAZ_SAT_DUTY` 0.95 (a zone at either rail is not settled: low then stays a test_stop at 1222 C, top 0.96); no held sample;
- then the dwell starts as from the band (the stretch counts from its start), flag `AUTOTUNE_AZ_FLAG_WIDE_SETTLE` 0x20000000u ("wide_settle", informational);
- the dwell uses each zone's OWN mean reading over the dwell, T_i, wherever it now uses `t_test_c` for that zone: K_i = (T_i - T_amb) / u_inf,i in
  `az_ws_dwell_result`, the two-point refit and the incremental K at T_i. Three doubles of sums and one counter in `az_ws_t` (PSRAM).
Effect it should have (read off the timelines, not run): the `nom_947` dwell would count from about 32 400 s instead of 42 629 s (about 2 h 50 min earlier);
`low_995` from about 34 200 s instead of 44 309 s (about 2 h 50 min earlier). A 0.05 C/min drift biases a zone's hold duty by r / k' = 0.009 (4 % of the middle zone's 0.23, 1 % of the others): accepted, the zone that carries it
has the smallest gains of the three.

## 3. ATBOUND fall-back (Q3)
**Why the existing skip did not fire at 1.97 and 2.3 windows.** Two different periods. The up-front skip (`az_rl_window_too_long`, relay.c:175) predicts the
period from tau = K / k' (about 12 600 s) and the default dead time 100 s plus half a window (the tangent, 577 to 607 s x 0.25 = 149 s, is not over
1.5 x 100 s): predicted ultimate period about 520 s = 8.6 windows, far over 3. The fit gate (`az_res_relay_fit`, relay.c:1390) and the in-relay backstop test the
RAW relay oscillation period, which passed (at least 180 s, else the result would have been NO_RELAY_FIT). The 118 s and 138 s are the MATCHED ultimate period
(`aaz_ultimate_point` on the FOPDT matched at the relay point), whose dead time is 15 to 45 s: shorter than one 60 s heater window, so the matched model is
the window's quantisation, not the loop. An up-front change cannot see this without a measured dead time; the fix is after the fit.

**Rule FB**, in `az_result_build` (relay.c:1739) after `az_res_full`:
- trigger: any zone's FULL result ended REFUSED with `AUTOTUNE_AZ_RF_BOUNDS`, OR the matched ultimate period `rs_tu` < `AZ_RL_PERIOD_MULT` (3) x the longest zone
  window. (A Kp up to 1.5 x the bound is still clamped, as now, only when the matched period is at least 3 windows.)
- action, ALL zones together: rebuild every zone with `az_res_simc(w, k, extra | AUTOTUNE_AZ_RF_RELAY_FALLBACK)`, kind SKIPPED, after clearing the slot
  (keep `l_meas_s`); new per-zone flag `AUTOTUNE_AZ_RF_RELAY_FALLBACK` 0x1000000u ("relay_fallback"; not in `AZ_PERSIST_REFUSED_RF_MASK`, so the fingerprint stays);
  set the run flag `AUTOTUNE_AZ_FLAG_RELAY_SKIPPED` (meaning, documented: no relay result is used for the gains; RELAY_DONE stays set) so the result is SAVEABLE
  ON REQUEST through the existing rule (`autotune_az_flags_save_on_request`): owner presses Save, never automatic (owner: a relay-skipped result is shown and the
  owner saves it).
- only on a soaked dwell: with NOT_SOAKED the relay alone stood behind the result (E3s); when the relay is withdrawn, every zone stays REFUSED [refused_not_soaked].
- why all zones: Accept is all or nothing, the relay is one common-mode measurement (one Tu for all zones), and the only firing evidence is for an all-dwell-only set
  (nom, `fire_3z_nom_cton`: +0.11 / +0.16 / -0.69 cone, 16 h 47 min, no trip). A mixed set (mid Ti 342 s beside neighbours at 3789 and 3759 s) was never fired.
- the shadow gains a FULL result already prints are not used: `az_res_simc` also applies the NO_L, LOOP_WEAK and bound checks, which the shadow does not.

## 4. Per-zone acceptance of a soaked kiln with one unconverged zone (Q4)
In `az_ws_dwell_soaked` / `az_dwell_finish`: a zone that is ok and STATIONARY but whose u_inf did not converge (high: bottom zone, u_inf 0.8084) no longer
makes the run NOT_SOAKED. That zone takes u = the mean delivered duty of its last stationarity window (the window `aaz_stationary` already compares, 0.3 x
max(tau, floor)) instead of the extrapolated u_inf, and the per-zone flag `AUTOTUNE_AZ_RF_UNCONVERGED` 0x2000000u ("unconverged"). The run is NOT_SOAKED only if a
zone is not stationary or its fit failed (unchanged meaning for those). The dwell keeps running to the 4 h maximum while a zone is unconverged (no change to
when it ends). Effect on the gains: SIMC Kp = 1 / (0.034 K + k' L'), so a K a few percent low raises Kp by less than that; Ti = 0.3 K / k' falls by the same few
percent. With the relay done the result is FULL with LOW_CONFIDENCE as today (E3s: the relay measured the loop); with the relay skipped it is SKIPPED and saveable
on request. The new saveable population needs an accuracy measurement before it lands (owner rule, section 6, package P2).

## 5. What the owner sees (Q5; estimates, to be replaced by the builder's measured rows)
| Bracket | Level tested (stated 1222.2 C) | Result per zone | Flags (run) | Approx. end |
|---|---|---|---|---|
| nom | about 950 C | SKIPPED x3 [relay_fallback, tangent_l], Kp about 0.018 / 0.0064 / 0.020, Ti about 3900 / 14 400 / 3700 s | hr_fired, hr_headroom, wide_settle, dwell_done, relay_done, relay_skipped | about 12 h 20 min |
| low | about 990 C | SKIPPED x3 [relay_fallback, maybe unconverged] if every zone is stationary in the dwell; else REFUSED x3 [refused_not_soaked] (open, section 7) | hr_fired, hr_headroom, wide_settle, dwell_done, ... | about 14 h 00 min |
| high | 931 C (top zone at 0.92 of its power) | SKIPPED x3 [tangent_l; bottom also unconverged] | hr_fired, dwell_done, relay_skipped | about 13 h 30 min to 14 h 30 min |
| asrun | about 825 C | SKIPPED x3 [tangent_l] if the relay cannot be sized (top near 0.85), else per rule FB | hr_fired, hr_ramp, ... | about 10 h 00 min to 12 h 30 min |

Page sentences (plain words; no claim about how the gains will fire):
- nom: "You asked for the test at 1222 C. While the kiln was climbing, the top zone needed more than about 80 % of its power to hold its temperature from 950 C
  on, so the test was taken at 950 C. Above that this kiln has too little spare power to control a hold. The relay check could not measure the control loop (its
  period was shorter than three 60 s heater windows), so these gains come from the hold measurement alone. They are not saved automatically. The run took
  12 h 20 min."
- low: the same first two sentences with its level; if refused: "The hold at 990 C did not settle within 4 h, so no gains could be measured."
- high: "The kiln stopped climbing at 931 C: the top zone needed 92 % of its power there. The test was taken at 931 C with almost no spare power on the top
  zone. The bottom zone's power had not finished settling after 4 h; its value is the average over the last stretch of the hold. The relay check was skipped (no
  room to swing the power). These gains are not saved automatically."
- asrun: "The kiln ran short of power at 825 C, below the planned checkpoint (919 C), so the test was taken at 825 C." then the relay sentence that applies.
Durations in hours and minutes; the level in the selected unit. The page texts live in the zones page (flash), not in DRAM.

## 6. Build plan (Q6): packages in order, each useful alone
Common to all: sensor-on rows with `KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1`, no-sensor rows without both; the `ownerkiln_rows.py` environment otherwise; print per
zone at dwell end `dz_ok / dz_soaked / dz_conv / u_inf / last-window u` and `kp_use`, `kprime_cold` (test-only prints, as AT-C6 did). Results with the firmware's
own flag tables. One heavy run at a time.

**P1 ATBOUND fall-back (rule FB).** Result build only, no change to the run path.
- Unit tests (`test_autotune_engine_allzones*`): a synthetic relay fit with kp x span 3.5 x the bound gives SKIPPED x3, RELAY_FALLBACK on every zone, RELAY_SKIPPED
  and RELAY_DONE set, `autotune_az_flags_save_on_request` true; matched Tu 2 windows with in-bound gains gives the same; all in bounds and Tu at least 3 windows
  gives FULL, bit-identical to today; NOT_SOAKED + relay done + out of bounds stays REFUSED [refused_not_soaked]; the fallback gains equal the no-relay result of
  the same data (relative 1e-6).
- Negative tests (`tools/negtest.ps1`, preset kilnfw-host): delete the fallback call (the first test must fail); drop the soaked condition (the fourth must fail);
  replace "any zone" by "zone 0 only" (a test with only zone 2 out of bounds must fail).
- Rows: ownerkiln nom, low, high at the default level (910 C) with the relay, sensor on and off: nom must give SKIPPED x3 with the gains of `nom_def_nr`
  (0.01814 / 0.00634 / 0.01940) within 1e-4 relative; low stays REFUSED [refused_not_soaked] (`low_def`, not soaked); `sim_at_e3q`, `sim_at_m1`: every row whose
  dev result is FULL and in bounds is unchanged (list any row whose kind changes, with its matched Tu in windows).
- Acceptance: the cone 6 firing with the nom fallback set is the existing row (same gains): +0.11 / +0.16 / -0.69, 16 h 47 min, no trip. No e3q or m1 row worse.

**P2 per-zone acceptance (section 4).** Change in `az_ws_dwell_soaked`, `az_ws_dwell_result`, `az_res_refusal` reads unchanged flags.
- Unit tests: three zones stationary, one unconverged: not NOT_SOAKED, that zone flagged UNCONVERGED, its K from the last-window mean; one zone not stationary:
  NOT_SOAKED as today; a held sample in the last window: not stationary (fail closed).
- Negative tests: make the unconverged zone use u_inf (the K test must fail); drop the stationarity requirement (the not-stationary test must fail).
- Rows: ownerkiln high at 1222.2 C (sensor on and off): expect SKIPPED x3 at 931 C; e3q and m1 unchanged where dev soaked. **Accuracy (owner rule, before landing):**
  every e3q / m1 / ownerkiln row that newly becomes saveable fires cone 6 and cone 04 through `sim_realexec` with its own gains; acceptance: within 0.35 cone where
  the same plant's dev-saveable or oracle-gain firing is within 0.35, and never further out than that reference firing by more than 0.1 cone; list every row.
- **As built (2026-12-25).** `az_ws_dwell_acceptable`, `az_ws_dwell_take_unconverged`, flag `unconverged` 0x2000000; a stationary unconverged zone is acceptable only when its last-window mean and the full-fit u_inf agree within 3 percent (`AZ_UNCONV_AGREE_FRAC`), and its hold duty is their midpoint; storage: relay passed in bounds, same storage; relay passed with a zone out of bounds, refused before and a saveable-on-request fall-back now; relay ran and its fit failed, refused as before; relay skipped or ended for time, cap or budget, refused before and saveable on request now; LOW_CONF only on the unconverged FULL zone; numbers in `docs/AUTOTUNE_ALL_ZONES.md` "Per-zone acceptance as built". It does not by itself make any ownerkiln row saveable: the high bracket middle zone is not stationary (-2.24 % against the 2 % rule at a duty of 0.22), which goes to P3. One `sim_at_e3q` seed changed (`small_tau60_pwr1p5`). The "held sample in the last window" test was not built: the dwell series carries no held-reading marker today.

**P3 wide settle (rule WS).**
- Unit tests on `az_settle_sample` with synthetic rings: zones at +5 / 0 / -1 C, flat, duties 0.3 / 0.8 / 0.8 for 30 min: dwell starts, flag set; the same with a
  zone at 0.96 commanded: no start; with a slope of 0.06 C/min: no start; with one zone 10 C off at 950 C (band 9.4 C): no start; per-zone T_i used in K_i.
- Negative tests: remove the rail condition (the 0.96 test must fail); widen the slope to 1 C/min (the 0.06 test must fail).
- Rows: nom at 947.7 C stated (the `nom_947` row) and low at 995 C stated (`low_995`): dwell start at least 1 h earlier than today; the result no worse (soaked or
  not, kinds); e3q and m1: settle times and T_test listed, no row's result kind worse, `sim_witness` unchanged.

*P3: measured 2026-12-25, not adopted, see ATHEADROOM_P3.md.*

**P4 rule HR-C.** Then **P5 rule HR-R** (it changes the checkpoint flow, so it lands last).
- Unit tests for `aaz_headroom_common`: the nom window at 950 C (u 1.00 / 0.52 / 1.00, r 1.22 / 1.23 / 1.05 C/min, k' 0.087 / 0.087 / 0.099, u_cp 0.750 / 0.281 / 0.791)
  gives P >= 0.80 on the top zone; the nom window at 924 C (u 0.80 / 0.31 / 0.85) gives no judgement (no zone at the rail); a healthy window (u 0.6, r 2 C/min) gives
  P < 0.6; NaN or zero k' or u_cp gives no judgement; one zone gives u - r / k'. Engine-level: a held sample inside the window never advances the count; firing sets
  HR_FIRED and HR_HEADROOM and T_test = the fired zone's reading.
- Negative tests: threshold 2.0 (the nom 950 C test must fail); ignore `cw_h` (the held-window test must fail); drop the rail condition (the 924 C test must fail).
- Rows (sensor on, relief on, and sensor off): ownerkiln nom, low, high, asrun at 1222.2 C, three zones; nom and asrun one zone; if the harness gets a kiln-maximum
  switch (recommended: `KILN_TUBE_KILNMAX`, the owner device has 1355 C), repeat nom at 1355 C. Standard: `sim_at_e3q`, `sim_at_m1`, `sim_tube_study` (default rows),
  `sim_witness`, `size_1h_1z_b20`, `size_20min_1z`.
- Acceptance: (a) nom and asrun store a saveable result (kinds SKIPPED or FULL, no REFUSED) in both sensor settings, no guard trip, run under 16 h; the fired level's
  true maximum hold (the m1 oracle `m1_hold_u` at that level) between 0.75 and 0.90; (b) low and high: no worse than today (today nothing is stored); (c) e3q and
  m1: no row whose dev run ends at its stated or nominal T_test changes T_test by more than 0.5 C unless its true maximum hold at dev's T_test is over 0.85; the m1
  T* gate (T* - 60 to T* + 40 C) still passes; no result kind worse on any row; (d) a cone 6 firing (h10, `sim_realexec`) with each newly stored ownerkiln set:
  within 0.35 cone on every zone where the plant reaches cone 6 with oracle gains, and never further from the target than the firing with the dwell-only set of the
  910 C autotune (nom: +0.11 / +0.16 / -0.69); duration listed. Rows that cannot reach cone 6 (high, asrun) report the error, not a pass.

Budgets: all new state lives in `az_ws_t` (PSRAM heap); new flag names are const tables in flash; no new route, no stored setting, no change to
`az_result_t`, `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS` or `AZ_PERSIST_REFUSED_RF_MASK` (the persisted fingerprint stays). The builder checks `.dram0.data` and `.dram0.bss`
in the size report of each package and that the status JSON with every flag set still fits its buffer.

## 7. Risks and what could not be determined (Q7)
- **Above 600 C everything is extrapolation.** HR-C reads the plant's own loss as it climbs, so where it fires follows whatever the real kiln does; that it fires
  near the true headroom level rests on two sim checks of the split bias (0.05 on nom at 947.7 C, about 0.07 on high at 931 C). The bias may differ on the real kiln.
- **k' sets the level** (20 % error moves it by about 50 C). kp_use was reconstructed, not printed; k'_cold (used by HR-R) was not seen at all. First measurement of P4.
- **Healthy-kiln effect of HR-C at 0.80** is not measured; the fall-back value 0.85 is ruled in advance (section 1).
- **low**: whether any zone is stationary in a 4 h dwell at about 990 C is not known (the 995 C proxy ran out of time after a 3 h 20 min settle, and its per-zone
  dwell verdicts were not printed). If not, low still stores nothing.
- **high** keeps a test at 931 C with the top zone at 0.92: the existing detector fires before HR-C can, and the checkpoint cannot lower below itself. A result
  at no control headroom on one zone; flagged, saveable on request only, accuracy to be measured.
- **The relay period rests on the face heat capacity, a fixed prior.** Rule FB does not depend on it (it acts on any out-of-bounds result or a matched period under
  3 windows, whatever caused it); P2, P3 and HR-R do not use the relay at all; HR-C does not either.
- The one-zone ownerkiln rows are a harness mapping artefact; one-zone behaviour is only checked on the stock one-zone presets.
- Not designed: the no-sensor guard 1 band (S1 of AT-C6). With HR-C and HR-R the runs leave the two places where it tripped (SETTLE at 1217 C, RAMP at 879 C);
  the no-sensor rows of P4 must show that, not assume it.
- ATC6_STUDY.md says the top zone's true hold at 1200 C is 0.838 on nom; that cannot be the same quantity as T* = 947.7 C (where the oracle's maximum hold is 0.85
  and the dwell measured the top zone at 0.850). Nothing here relies on the 0.838 figure.

## 8. AT-BUDGETDEAD (as built 2026-12-25, host-simulated, not kiln-verified)

**Defect.** The 16 h budget hold of the all-zones autotune can lower the test level while the run is already in SETTLE (no phase change). Zones above the new level then cut their duty
and a zone at its reachable maximum, drained by them, falls at full command: the "falling at full command" rule (`az_guard_sample`, `autotune_engine_allzones_guard.c`) read that as a
dead element and aborted a healthy run. The top zone's own command was also cut after the lowering (its 10 min mean command fell from 1.000 to 0.878 at 51 000 s and then came back above 0.95).

**Timeline** (ownerkiln nom bracket, cone 6 level 1222.2 C, kiln maximum 1355 C, current sensors on; `data/atheadroom/budgetdead/`). Zone index order of the plant: 0 = bottom,
1 = middle, 2 = top (`ownerkiln_build`: `mass_share[0]` is the bottom; the harnesses print "bottom / middle / top"); the engine's reason text counts from 1, so "zone 3" is the top zone.

| time | what |
|---|---|
| 46 814 s (13 h 00 min) | SETTLE begins at 1222.2 C |
| 50 400 s (14 h 00 min) | budget hold: T_test 1222.2 -> 1210.4 C (the lagging zone's reading), in place |
| 50 610 s | bottom reads 1220.3 C (duty 0.80), middle 1227.3 C (0.66), top 1209.9 C (0.94, its reachable maximum): the first two cut their duty, the top zone is drained (slope -0.13 C/min and falling to -0.27) |
| old: 51 450 s (14 h 17 min) | engine abort "zone 3 or a neighbour: element weak or dead, or TC out of place" (false) |
| fix: 51 990 s (14 h 26 min) | DONE with the out-of-band test stop, flags 0x80008C, T_test 1210 C, nothing stored; reason "zone 3 or a neighbour: element weak or dead, or at its reachable maximum, out of band, no dwell" (the text now names the neighbour, like the abort it replaces; 95 characters, the status reason buffer holds 95) |

**Fix.** `az_enter_settle`, when it is called while the phase already is SETTLE (an in-place lowering), clears `gd_fall`, `gd_pin`, `gd_pre` and sets workspace byte `gd_inplace`.
`az_guard_sample` clears `gd_inplace` on every phase change. `gd_inph` is not reset by the lowering, so the 10 min window still holds samples from before it (the counters restart, the window does not). While it is set in SETTLE the falling condition also needs `slope_k <= S_n - 0.05 C/min`, S_n = mean 10 min slope of the
other zones whose 10 min mean command is under 0.95 (`azg_peer_slope`). With no such zone (one zone, or every other zone at full command) the old rule applies unchanged.
`az_ws_init` zeroes the byte for a new run. One byte in `az_ws_t` (PSRAM heap, beside `gd_ph` and `gd_pre`; no flash table, no persisted layout, no stored setting).

**Paths that change the level** (`az_climb_end_check` is the only caller of `az_enter_settle`):

| path | phase when it fires | enters SETTLE with | counters |
|---|---|---|---|
| climb detector fires (HR-C / grey-box, including rule B6) | CLIMB | a phase change; level below the stated one | restart in `az_guard_sample`; `az_enter_settle` sets `gd_inplace` (AT-FALLCLIMB, section 8.1), kept into SETTLE, cleared when SETTLE ends |
| budget hold in CLIMB, or in the single no-checkpoint ramp | CLIMB / RAMP | a phase change; level below the stated one | the same (this was open residual (a): the old rule judged again after 600 s; closed by section 8.1) |
| checkpoint plan (atplan) reaches the planned level | CLIMB | a phase change; level below the stated one | the same |
| nominal T_test arrival | CLIMB / RAMP | a phase change; level equals the stated one | restart in `az_guard_sample`; `gd_inplace` stays 0 (no lowering, no neighbour cut) |
| budget hold in SETTLE | SETTLE | in place: no phase change | reset by `az_enter_settle`; the fall rule is neighbour-relative until the phase changes |
| reach stop (`az_reach_stop`) | any | ends the run, no SETTLE | not applicable |

**Kill rows** (`KILN_TUBE_BDKILL=zone,delay_s`: the element of that zone, 9 = all, dies `delay_s` seconds after the budget lowering; same bracket; `data/atheadroom/budgetdead/kill_table.txt`,
`summary_kill_*`). Coordinator ruling: a guard trip counts as caught; the +30 min rows are never reached (the run has ended) and were replaced by +5 min rows. Drop = level 1210.4 C minus
the named zone's reading at the end (two different measures, see the note under the table).

| element killed | delay | old engine: end s, kind, zone, drop | fix: end s, kind, zone, drop |
|---|---|---|---|
| bottom (index 0) | +2 min | 50 991, guard 1 trip, ESP zone 0 bottom, 19.2 C | same |
| bottom | +5 min | 51 111, guard 1 trip, ESP zone 0 bottom, 18.5 C | same |
| bottom | +10 min | 51 351, guard 1 trip, ESP zone 0 bottom, 17.7 C | same |
| middle (index 1) | +2 min | 51 121, guard 1 trip, ESP zone 2 top, 12.5 C | same |
| middle | +5 min | 51 230, engine abort "zone 3 or a neighbour: element weak or dead, or TC out of place" (top), 7.1 C | 51 241, guard 1 trip, ESP zone 2 top, 12.5 C |
| middle | +10 min | 51 350, engine abort, zone 3 (top), 6.7 C | 51 462, guard 1 trip, ESP zone 1 middle, 8.4 C |
| top (index 2) | +2 min | 50 790, engine abort, zone 3 (top), 4.9 C | same |
| top | +5 min | 50 941, guard 1 trip, ESP zone 2 top, 21.1 C | same |
| top | +10 min | 51 241, guard 1 trip, ESP zone 2 top, 23.1 C | same |
| all three | +2 min | 50 770, engine abort, zone 3 (top), 4.3 C | same |
| all three | +5 min | 50 941, guard 1 trip, ESP zone 2 top, 23.5 C | same |
| all three | +10 min | 51 241, guard 1 trip, ESP zone 2 top, 25.7 C | same |

("Guard 1 trip" is the ESP thermal guard "G1 heating failed". The two drop measures differ: for a guard trip it is the instantaneous reading at the trip; for an engine abort it is the last 30 s timeline sample, a 10 min mean-based view of the run, so the two columns are not comparable with each other.)

Only the middle-zone kills at +5 and +10 min of the table above differ between the old engine and the fix: the old false abort is replaced by a guard trip 11 s (+5 min) and 112 s (+10 min) later. That
comparison covers elements that die completely (power left 0 %) and is all the table says.

**Weak (not dead) elements and a late death: six more rows** (`KILN_TUBE_BDKILL=zone,delay_s,power_left_pct`, same bracket, `runrow_weak.sh`, `data/atheadroom/budgetdead/summary_weak_*`; old = 76255750d plus the
harness switch, fix = this change; delay after the lowering at 50 400 s; end in seconds):

| element, power left, delay | old engine end | fix end | later by | what the fix ends with |
|---|---|---|---|---|
| middle (1), 0 %, +15 min | 51 440, engine abort "zone 3 or a neighbour: element weak or dead, or TC out of place" | 51 810 | 370 s | flagged test stop |
| middle, 30 %, +2 min | 51 180, same abort | 51 420 | 240 s | flagged test stop |
| middle, 60 %, +2 min | 51 250, same abort | 51 540 | 290 s | flagged test stop |
| middle, 60 %, +5 min | 51 300, same abort | 51 600 | 300 s | flagged test stop |
| middle, 80 %, +2 min | 51 330, same abort | 51 690 | 360 s | flagged test stop |
| bottom (0), 80 %, +2 min | 51 400, same abort | 51 830 | 430 s | flagged test stop |

In all six the old abort becomes the flagged test stop (state DONE, flags 0x80008C = test stop 0x80 and T_TEST_BUDGET 0x800000 plus the usual 0x0C), 240 to 430 s later, and guard 1 did not act (no guard
trip in any of the twelve runs). So the statement "a dead element is caught at most 112 s later and no other end is delayed or removed" was wrong: a dead or weak element that is NOT already caught by
guard 1 is now caught as a flagged test stop, up to about 7 min (430 s) later, instead of an abort of the run. **Hard bound.** `az_guard_budget_hold` fires only when `elapsed + 600 + 5400 < 57 600` and
`elapsed + 1800 + 5400 >= 57 600`, that is from 50 400 s to before 51 600 s; `az_guard_budget_out` ends SETTLE at `elapsed + 5400 >= 57 600`, 52 200 s. The in-place flag can therefore matter for 30 min at
most (50 400 s to 52 200 s) and the run ends then in any case.

**Is anything stored or saveable after those ends?** No. In all six fix rows the run ends DONE with flags 0x80008C; `TEST_STOP` and `T_TEST_BUDGET` are both in `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS`, all three zone
results are kind REFUSED (4) with reason flag `REF_TEST` (0x0200), the harness prints "RXGAINS none (a result was withheld or has no gains)", and `az_persist_save_done` stores nothing for a run with a
blocking flag (it erases an older record instead). Nothing is saveable on request. The same holds for the six old rows (they end ABORTED, no result).

**All 16 ownerkiln autotune rows** (`all_rows_old_vs_fix.txt`): only nom / cone 6 / sensors on moves; the sensors-off row ends at 13 h 22 min, before the budget hold, with or without this change.

**Byte identity** (old = origin/dev plus the default-off harness switches, fix = this change; `sim_at_m1`, `sim_at_e3q`, `sim_witness`, `sim_autotune_ab` and the default
`sim_tube_study` run, built separately and compared with `cmp`, cwd `firmware/KilnFW/App/test`): output identical for all five except the wall-time figure on the last line of
`sim_witness` (760.1 s against 743.5 s). No line moved, because none of these runs lowers the level in place during SETTLE; no pin was changed.

**Caveats.** This plant is an extrapolation above about 600 C (the fit data of the owner's kiln stop there; see `OWNERKILN_MODEL.md`). Whether the real top zone drains this way
depends on the zone coupling, which the log does not determine. The 0.05 C/min margin and the 0.95 neighbour filter are the existing `AZG_PIN_RISE_C_S` and `AZG_PIN_DUTY`; no new
constant. A dead or weak element is still ended by the faster fall, by guard 1, by the other guards or, for the weak rows above, by the flagged test stop 240 to 430 s later than the old abort; see the six rows. Kilns without current sensors are not covered by this evidence: the sensors-off cone 6 row ends before the budget hold (13 h 22 min), so no kill row exists for it.

**Open residuals (also in `docs/KNOWN_ISSUES.md`).**
(a) CLOSED by section 8.1 (AT-FALLCLIMB, 2026-12-25): a lowering from CLIMB or the single no-checkpoint ramp now gets the neighbour-relative rule for the whole SETTLE, not only the first 600 s.
(b) Once one neighbour has reached the new level and stopped falling, the mean of the neighbour slopes moves toward zero and a healthy pinned zone can trip the rule again (unit probe: neighbours 0.00 and
-0.40 C/min, zone -0.27, threshold -0.25). A neighbour whose thermocouple reading is held flat acts the same way. Stays open.

### 8.1 AT-FALLCLIMB (fix A, as built 2026-12-25, host-simulated, not kiln-verified)

**Defect.** Rule B6 (section 9) lowers the level from CLIMB, a phase change, so `gd_inplace` stayed 0 and the plain "falling at full command" rule judged the SETTLE that follows. When the engine lowers the level, the neighbours above the new
level cut their duty and a zone at its maximum is drained (the mechanism of the budget hold in SETTLE). Probe nom, top element -20 % (ratio 0.684), cone 6, sensors on: B6 lowers to 947 C and the engine aborted
"zone 3 or a neighbour: element weak or dead" in SETTLE, one sample after 1800 s (top command 0.95, 8.2 C under the level, slope -0.079 C/min; the bottom and middle zones fell faster, -0.20 and -0.17 C/min). A healthy kiln.

**Fix.** `az_enter_settle` (`autotune_engine_allzones.c`), when called from CLIMB or RAMP (a phase change), sets `gd_inplace = 1` when the new level is more than 0.5 C under the stated one
(`s_at.az_t_stated_c`), else 0 (nominal arrival: no lowering). `az_guard_sample` clears the byte on every phase change except the one into SETTLE, so the flag lasts until SETTLE ends. In SETTLE the rule is the
neighbour-relative one of section 8 (the zone must fall 0.05 C/min faster than the mean of the neighbours whose command is under 0.95; no such neighbour, or one zone: the old rule). No new constant, no new field. Tests: `test_atfc_climb_lowering_fall`.

**Kill sweep, SETTLE** (`KILN_TUBE_BDKILL=zone,delay_s,remaining,1`: the element of the zone drops to `remaining` of its power `delay_s` seconds after the first lowering below the stated level is seen in SETTLE or later;
nom and high (maximum ramp 150 C/h) brackets, cone 6, sensors on and off, 3 zones, remaining 0, 0.3, 0.6, 0.8, delays 2, 10, 30, 60 min, before and after fix A = 384 runs; table
`data/atheadroom/p4b6_check/kill_settle_sweep.tsv`, raw rows `kill_settle_sweep_raw.jsonl`). 185 of the 192 pairs are identical. Seven differ, all the dead MIDDLE element (index 1), sensors on: the run ends as a flagged test stop instead of the abort, later:

| bracket, middle element dead | delay after the lowering | before: abort after | after: flagged test stop after | later by | peak true element over the level |
|---|---|---|---|---|---|
| high | 2 min | 1200 s | 1520 s | 320 s | +8.9 C |
| high | 10 min | 1060 s | 1360 s | 300 s | +4.0 C |
| high | 30 min | 1070 s | 1200 s | 130 s | +1.5 C |
| nom | 2 min | 1680 s | 2820 s | 1140 s | +8.9 C |
| nom | 10 min | 1590 s | 2690 s | 1100 s | +7.3 C |
| nom | 30 min | 1550 s | 2870 s | 1320 s (22 min) | +6.5 C |
| nom | 60 min | 1610 s | 3210 s | 1600 s (27 min) | +4.9 C |

**Ruling (owner, 2026-12-25): the kill delay is accepted.** A dead middle element, sensors on, nom, 30 and 60 min after the lowering, is caught 22 and 27 min later than before (before = B6 without fix A, not origin/dev: on origin/dev there is no lowering from the climb and so no such abort); the new limit is 30 min. Reasons: the
peak true element temperature of the changed rows stays within 8.9 C of the level (the unchanged guard 1 rows reach 12.8 C and are identical before and after), and no dead-element run (48 of 192) ends with anything saveable, before or after; the seven changed rows differ only in "abort" against "flagged test stop". Thirteen
weak-element rows (middle element at 60 or 80 %) are saveable on request, before and after, unchanged by this fix. The same dead-element rows with sensors off, and every other weak row, are identical. Extrapolated above 600 C.

## 9. AT-HEADROOM P4 variant B6 (as built 2026-12-25, host-simulated, not kiln-verified)

**What is built.** While the run climbs, with two or more zones and a checkpoint done: the hungriest zone's hold power P (rule HR-C, `aaz_headroom_common`) is at least 0.80 (`AAZ_HRC_DUTY`) for 10 min with a zone at the rail (mean command at `AAZ_SAT_DUTY`), AND P extrapolated to the stated level with the cautious slope (`aaz_reach_power`: least squares over the P values of the last 100 C, at least 4 values, slope minus its standard error, used only when positive) is above 1.00 (`AAZ_HRC_REACH_LIMIT`). Then `az_ws_climb_common` (called from `az_climb_detect` after the per-zone `az_ws_climb_gone` test) fires the level early exactly as the climb detector does: `fire_pending`, `t_fire_c` the fired zone's last good reading, flag `HR_FIRED`. One-zone kilns and runs without a checkpoint do not get the rule. A held reading in the 10 min window, a zone without k' or checkpoint duty, or no zone at the rail gives no judgement (the count stays).

**User text.** `HR_FIRED` now has two causes (a zone stopped climbing; or a zone was still climbing but holding the asked level would need more than full power). The zones page says for both: "The heaters could not bring every zone to it and hold it there, so the test was taken at Y." and the Notes label is "heaters could not hold the level". Temperatures follow the selected unit.

**The 13 rows that move against base `40786b9a7`** (harness rows of `sim_autotune_m1` and `sim_autotune_e3q`; the m1 file lists some runs in two sections, so 7 m1 rows are 5 distinct runs). Per row: level, run flags, hours, result kinds of the three zones (1 FULL, 2 SKIPPED, 3 QUICK, 4 REFUSED), the largest K_i and w_i error over the zones against the plant truth at the chosen level, and the engine's own decision (`autotune_az_flags_accept_ok`, `autotune_az_flags_save_on_request` and `autotune_az_result_storable_inl`, not flag masks). Per-zone numbers: `data/atheadroom/p4b6/zone_accuracy_13_rows.tsv`; the tables of the earlier comparison: `data/atheadroom/p4b6/cmp_m1.tsv`, `cmp_e3q.tsv`.

| harness row | plant | base (40786b9a7) | new (B6) |
|---|---|---|---|
| m1 hold-limited (x0.78, x0.74) | big_underpowered_top | 968.2 C, 0x10146, 15.3 h, kinds 2/2/2, K 0.000, w 0.000, on request | 940.2 C, 0x40146, 14.9 h, kinds 1/1/1, K 0.002, w 0.001, auto saveable |
| m1 hold-limited (x0.78, x0.74) | big_underpowered_top | 936.4 C, 0x10146, 15.5 h, kinds 2/2/2, K 0.002, w 0.001, on request | 890.8 C, 0x410146, 15.3 h, kinds 3/3/3, K 0.002, w 0.001, on request |
| m1 forced no-fit | big_underpowered_top | 925.6 C, 0x10146, 15.3 h, kinds 2/2/2, K 0.001, w 0.001, on request | 890.8 C, 0x410146, 15.3 h, kinds 3/3/3, K 0.002, w 0.001, on request |
| m1 weak top presets | big_underpowered_top | 968.2 C, 0x10146, 15.3 h, kinds 2/2/2, K 0.000, w 0.000, on request | 940.2 C, 0x40146, 14.9 h, kinds 1/1/1, K 0.002, w 0.001, auto saveable |
| m1 weak top presets | big_underpowered_top | 936.4 C, 0x10146, 15.5 h, kinds 2/2/2, K 0.002, w 0.001, on request | 890.8 C, 0x410146, 15.3 h, kinds 3/3/3, K 0.002, w 0.001, on request |
| m1 weak top presets | big_underpowered_top | 904.6 C, 0x81014C, 15.8 h, kinds 2/2/2, K 0.002, w 0.002, on request | 872.7 C, 0x410144, 15.5 h, kinds 3/3/3, K 0.001, w 0.001, on request |
| m1 dead zone 1 (weak middle) | big_uncoupled | 913.1 C, 0x81014E, 15.7 h, kinds 2/2/2, K 0.004, w 0.001, on request | 873.5 C, 0x40146, 15.8 h, kinds 1/1/1, K 0.005, w 0.003, auto saveable |
| e3q E3r | big_uncoupled | 889.8 C, 0x410146, 15.4 h, kinds 3/3/3, K 0.023, w 0.002, on request | 869.5 C, 0x410146, 15.6 h, kinds 3/3/3, K 0.018, w 0.001, on request |
| e3q E3r | big_uncoupled | 926.5 C, 0x410144, 15.7 h, kinds 3/3/3, K 0.032, w 0.000, on request | 877.8 C, 0x10344, 16.0 h, kinds 4/4/4, K 0.102, w 0.027, refused |
| e3q E3r | big_uncoupled | 895.5 C, 0x81014C, 15.6 h, kinds 2/2/2, K 0.032, w 0.002, on request | 876.2 C, 0x80144, 16.0 h, kinds 3/3/3, K 0.034, w 0.003, refused |
| e3q E3r | big_uncoupled | 889.7 C, 0x410146, 15.4 h, kinds 3/3/3, K 0.023, w 0.002, on request | 869.2 C, 0x40146, 15.8 h, kinds 1/1/1, K 0.017, w 0.002, auto saveable |
| e3q E3r | big_uncoupled | 922.5 C, 0xC1014C, 16.0 h, kinds 3/3/3, K 0.031, w 0.002, on request | 878.0 C, 0x10344, 16.0 h, kinds 4/4/4, K 0.066, w 0.010, refused |
| e3q E3r | big_uncoupled | 896.1 C, 0x10344, 16.0 h, kinds 4/4/4, K 0.030, w 0.008, refused | 875.5 C, 0x80144, 16.0 h, kinds 3/3/3, K 0.044, w 0.011, refused |

**Verdict.** Every row that is saveable without a request after the change and was not before (m1 968.2 to 940.2 C twice, m1 weak middle 913.1 to 873.5 C, e3q E3R 889.7 to 869.2 C) has K_i and w_i error at most 0.017 in every zone, inside the 5 % rule. The base engine decision for m1 913.1 C (0x81014E) is "saveable on request": `T_TEST_BUDGET` has been a request flag since atbudget2, so it was not blocked. **Got worse:** e3q E3R 926.5 to 877.8 C (K_i error 0.032 to 0.102, w_i 0.000 to 0.027, from on request to refused: REFUSED kind, not soaked), 922.5 to 878.0 C (K_i 0.031 to 0.066, on request to refused), 895.5 to 876.2 C (K_i 0.032 to 0.034, on request to refused with `RELAY_SHORT`), and 896.1 to 875.5 C (refused before and after, K_i 0.030 to 0.044). Four of the six e3q rows end refused after the change (two of them with the dwell not soaked, kind REFUSED, flags 0x10344); the runs end at about 16 h, the cap.

**Not covered here.** Everything above about 600 C is extrapolation of the owner's kiln model; the numbers are host-simulated, not kiln-verified. The low bracket still ends unsoaked at the 16 h cap, the asrun bracket never reaches the checkpoint (the rule needs it), and a one-zone kiln does not get the rule (`KNOWN_ISSUES.md`). Firings, brackets, noise and the false-abort question are measured by a separate study.

### 9.1 The pinned rule in the DWELL after a lowering (as built 2026-12-25, host-simulated, not kiln-verified)

**Second false abort.** Healthy ownerkiln, high bracket, maximum ramp 150 C/h, cone 6, sensors on or off (`KILN_TUBE_MAXRAMP=150`). Without B6 (origin/dev) the run finishes DONE at 990 C (15.46 h, flags 0x4010146, kinds SKIPPED x3, saveable on request).
With B6 the level is lowered from CLIMB to 958.2 C, and the top zone's command creeps from 0.84 to 0.95 over about 3 h while it reads 0.5 to 0.8 C under the level (in band); the "pinned" rule (command >= 0.95, not rising, 10 min) then aborted in the DWELL at 49 670 s (13.80 h):
"zone 3 or a neighbour: element weak or dead, or TC out of place". The same signature appears on nom at the default level with the top element -20 % and on low with the top -10 % (probe table below).

**Why the 990 C run survives** (timelines, `KILN_FC_TL=1`, one line a minute; top zone = index 2):

| run | level | DWELL entry | top command at entry | top command later in the DWELL | top reading against the level | gd_pre bit for the top zone |
|---|---|---|---|---|---|---|
| origin/dev | 990.3 C | 50 561 s | 0.98 to 0.99 (0.98 at 50 400 s, 0.99 at 51 300 s) | 1.00 from 52 200 s to the end (55 662 s) | 0.9 to 1.7 C under, slope -0.02 to +0.00 C/min | **set**: pinned at entry (window mean >= 0.95), exempt for the whole dwell |
| B6 | 958.2 C | 45 531 s | 0.94 | 0.94 until 47 700 s, 0.95 from 48 600 s | 0.5 to 0.8 C under, slope -0.01 to +0.02 C/min | **not set**: 0.94 < 0.95 at entry, so the zone is judged; pinned from 48 600 s, sustained 10 min: abort at 49 670 s |

So the 990 C run is exempted by the existing `gd_pre` rule (pinned at dwell entry); the 958 C run misses it by 0.01 in command at entry and is then judged on a command that creeps over 0.95 in band.

**Option 4 (exempt a zone that becomes pinned in band after a lowering): built, measured, rejected.** Zone pinned in the DWELL, in band (within 1.5 C of the level), not falling (slope above -0.05 C/min), after a lowering, two or more zones: treated like one pinned at entry.
Healthy 958 C run, sensors on and off: no abort, DONE at the 16 h cap with a flagged dwell result (the dwell never became stationary in 3.4 h), kinds REFUSED x3, nothing stored (K_i error 0.015, w_i 0.006 in the header; no firing possible). Dead elements: nothing saveable, delay at most 91 s,
peak true element at most +5.0 C over the level. **Failed condition:** a middle element weakened to 80 % 2 to 60 min into the dwell (high bracket, sensors on and off, 8 rows) ended DONE and saveable ON REQUEST with K_i error 0.227 to 0.243 and w_i error 0.254 to 0.269
(over the 10 % limit; the pinned rule is the only thing that stopped these runs before). Built to option 1 instead.

**Option 1 (built): a flagged test stop in place of the abort.** `az_guard_sample` returns the new `AZG_TEST_STOP` instead of `AZG_ABORT` when the pinned rule fires in the DWELL, two or more zones, and the level is more than 0.5 C under the stated one
(`azg_level_lowered`: the test `az_enter_settle` makes). The engine (`autotune_engine_allzones.c`) sets `AUTOTUNE_AZ_FLAG_TEST_STOP`, the reason text "zone N or a neighbour: element weak or dead, or at its reachable maximum, pinned in the dwell" (93 characters), and finishes DONE: all zones REFUSED
(`REF_TEST`), nothing stored, nothing saveable, like the SETTLE out-of-band stop. One zone, or no lowering: the abort as before. The falling-at-full-command rule (5 C under, falling) is unchanged and still aborts. No new field or constant; the enum gains one value. Tests: `test_athrd_dwell_pinned_in_band`.

**DWELL kill sweep** (`KILN_TUBE_BDKILL=zone,delay_s,remaining,2`: the element of the zone drops to `remaining` of its power `delay_s` after the DWELL that follows a lowering begins; nom and high (ramp 150), cone 6, sensors on and off, zones 0 (bottom), 1 (middle), 2 (top), remaining 0, 0.3, 0.6, 0.8,
delays 2, 10, 30, 60 min; before = fix A without this change, after = option 1; 384 runs; `kill_dwell_sweep.tsv`, raw rows `kill_dwell_sweep_raw.jsonl` in `data/atheadroom/p4b6_check/`):

| bracket, element | rows | before: ends | after: ends | later by | peak true element over the level | saveable before / after |
|---|---|---|---|---|---|---|
| nom, dead | 24 | guard 1 trip 20, abort 4 | guard 1 trip 20, flagged test stop 4 | 0 s | +4.6 C | none / none |
| high, dead | 24 | guard 1 trip 8, abort 16 | guard 1 trip 8, flagged test stop 16 | 0 s | +4.7 C | none / none |
| nom, weak (30, 60, 80 %) | 72 | guard 1 trip 43, dwell result 24, abort 5 | guard 1 trip 43, dwell result 24, flagged test stop 5 | 0 s | +5.0 C | 18 on request / the same 18 |
| high, weak | 72 | guard 1 trip 21, abort 51 | guard 1 trip 21, flagged test stop 51 | 0 s | +5.0 C | none / none |

Every changed row is an abort that becomes a flagged test stop at the same second. The 18 saveable-on-request rows (nom, middle element, power left 30 to 80 %) are identical before and after; their sets carry K_i error 0.225 to 0.58 against the weakened plant (rerun, sensors on). They are not new:
without B6 the nom run ends at the budget test stop before any dwell (no set), but origin/dev already ends the high ramp-150 run with a set when the middle element drops to 80 % 2 min into its dwell (`RXGAINS ok`), so a mid-dwell weakening that the dwell measurement does not see is an existing property of the engine, and this change neither adds nor removes any such row.
It stays open (`KNOWN_ISSUES.md`).

**The 958 C run, with the change.** DONE at 13.80 h as a flagged test stop (flags 0x40000C6), kinds REFUSED x3, nothing stored, sensors on and off identical. It therefore has no gains, no K and w error per zone and no cone 6 or cone 04 firing; the 990 C set of origin/dev (kinds SKIPPED x3, K 1177 / 3686 / 982 C, saveable on request)
has none to compare with. **This is a loss against origin/dev**: on this healthy kiln, B6 turns a set that is saveable on request into no set. Option 4 would not have kept it (its run ends REFUSED x3 as well). **Superseded by section 9.2:** B6 is now skipped once the checkpoint has planned a lower level, which this run has, so it ends as on origin/dev (990 C, saveable on request).

**Probes** (the 58 cases of the check document, item 3: nom, low, high, asrun; top element -5 to -30 %; ramp 150, 600, 900; all elements x0.85 and x1.2; default level; sensors on; origin/dev against this change; `probes_vs_origin_dev.tsv`): 22 end differently. Saveable on origin/dev and not now: **one**, `high_ramp150` (990 C on request to nothing, above; none after the plan skip of section 9.2, which restores it).
Newly saveable: `high_def_t90` (805 C, on request), `low_t85` (963 C, on request), `nom_pwr120_t80` (977 C, on request), `nom_t100` (976 C, on request). The four false aborts of the check document are gone and end as flagged test stops: nom top -20 % at cone 6 (947 C) by the SETTLE out-of-band stop (fix A, section 8.1), high ramp 150 (958 C, flags 0x40000C6), nom default top -20 % (835 C) and low top -10 % (968 C) by the DWELL stop of this section. **Standard cells** (16 ownerkiln autotune rows: low, nom, high, asrun; sensors on and off; cone 6 and default level; `cells_origin_dev_vs_new.tsv`): the six that move are
the six of section 9 (nom cone 6 on and off: nothing to on request; low cone 6: 14 h 30 min 1220 C to 16 h 00 min 1012 C, both refused; asrun default on and off: 805 to 779 C, same saveable); no cell that is saveable on origin/dev becomes unsaveable. **One zone** (`--zones 1`, nom and high, sensors on, all rows and firings): output
identical to origin/dev except the wall-clock field. Everything above about 600 C is extrapolation.

**Three weak-element e3q rows go from saveable on request to refused under B6** (rows of `sim_at_e3q`, big_uncoupled: 926.5 C to 877.8 C, K_i error 0.032 to 0.102; 922.5 C to 878.0 C, 0.031 to 0.066; 895.5 C to 876.2 C, 0.032 to 0.034; the table above). A fourth (896.1 C to 875.5 C) was refused before and after. That is the price of the rule in this section, accepted with it.

### 9.2 Review fix round (2026-12-25, host-simulated, not kiln-verified)

**B6 is skipped once the checkpoint has planned a lower level (ruling of the coordinator).** `az_ws_climb_common` returns at once when `w->t_plan_c > 0` (first return, `autotune_engine_allzones_fit.c`). The checkpoint plan (`atplan`) already lowered the level to what the run can finish in the 16 h limit; a second lowering from the same climb is not needed and it was what turned the healthy high ramp-150 run (section 9.1) into a flagged test stop. The 0.85 per-zone headroom rule (`az_ws_climb_gone`, called first in `az_climb_detect`) is not touched. Measured (builds of 3bbb83950, this change and origin/dev, same harnesses, one engine at a time):

| set | result against 3bbb83950 | result against origin/dev |
|---|---|---|
| `sim_at_m1`, `sim_at_e3q` (all rows) | byte-identical | the same 13 rows as section 9 |
| 58 probes | 57 identical, `high_ramp150` changes: 958 C flagged test stop to 990 C, flags 0x4010146, kinds 222, saveable on request | 21 of 58 differ (22 before); `high_ramp150` equal |
| 16 standard cells (4 brackets, sensors on and off, cone 6 and default level) | all 16 identical | the six rows of section 9.1 |
| nom cone 6, sensors on and off | unchanged: DONE 13 h 38 min, 976 C, flags 0x10144 (hr_fired, dwell_done, relay_skipped), kinds SKIPPED x3, saveable on request | was REFUSED / NOT DONE |
| kill sweeps, nom bracket (SETTLE and DWELL, 96 pairs each) | all 192 pairs identical | |
| kill sweeps, high ramp-150 bracket (96 pairs each) | all 192 pairs differ: the run has no lowering any more (level 990.3 C instead of 958.2 C), so the sweep behaves as origin/dev | |

High ramp-150 kill sweeps, before (3bbb83950) and after: SETTLE, before 5 DONE saveable on request, 20 flagged test stops, 71 guard 1 trips; after 3 DONE saveable on request, 8 aborts, 19 flagged test stops, 66 guard 1 trips; largest true element over the level 12.8 C before and 15.8 C after (level 958.2 and 990.3 C). DWELL, before 67 flagged test stops and 29 guard 1 trips; after 20 aborts, 12 DONE (6 saveable on request, 6 refused, flags 0x4010346), 64 guard 1 trips; largest over the level 5.0 C before and 4.8 C after. **No dead element (power left 0) ends saveable, before or after.** **What got worse than at 3bbb83950:** in the DWELL sweep six weak-element rows (middle element, power left 60 or 80 %, 2 or 10 min into the dwell, sensors on and off) end saveable on request that were flagged test stops before; they are the origin/dev behaviour that section 9.1 describes ("origin/dev already ends the high ramp-150 run with a set when the middle element drops to 80 % 2 min into its dwell"), not a new one, and their K_i error was not re-measured here (the rejected option 4 of section 9.1 measured 0.227 to 0.243 on the same population). In the SETTLE sweep the saveable-on-request rows move from the middle element at 60 % (5 rows) to 80 % (3 rows). Data: `data/atheadroom/p4b6_check/kill_sweeps_before_after_plan_skip.tsv` (the 192 pairs that differ), `kill_settle_sweep_plan_skip_raw.jsonl`, `kill_dwell_sweep_plan_skip_raw.jsonl` (both engines per row, `eng` a = 3bbb83950, n = after), `probes_vs_origin_dev.tsv` (`high_ramp150` row now equal to origin/dev).

**Accepted (ruling, M3): three weak-element runs move from saveable on request to saveable without a request at the lowered level** (m1 weak top x0.78: 968.2 to 940.2 C; m1 weak middle x0.50: 913.1 to 873.5 C; e3q weak element x0.50: 889.7 to 869.2 C). Accepted because the gains fit the kiln as it is (K_i error at most 0.017 against the weakened plant, w_i error at most 0.003) and origin/dev already does this for `big_underpowered_top`. The numbers above were re-derived after the plan skip: unchanged, because the m1 and e3q rows reach their lowering before any plan exists.

**Newly saveable nom cone 6 set.** The nom cone 6 set (976 C, saveable on request) has K_i error 0.097 and w_i error 0.100 against the plant truth, against 0.070 and 0.075 for the default-level set of origin/dev (948.5 C) (the review's measurement; not re-derived here). The set is saveable on request only; a firing with it ends 0.91 cone short because the top element is at its maximum, a property of the plant (`ATHEADROOM_P4B6_CHECK.md` section 1).

**Sustain count (L1).** "10 min in a row" now holds for the whole rule: a sample with no zone at the rail resets the count (it used to keep it), like a failed judgement; a held reading in the window or a zone without k' or checkpoint duty still keeps it (a gap in the data is not a failed judgement). Measured: `sim_at_m1`, `sim_at_e3q`, the 58 probes and the 16 cells identical to before the reset. Test `test_athrc_climb`. **Reach level (L2):** `w->t_test_c` in the reach test is the stated level in every reachable case (it changes only when the checkpoint plans a lower level, now excluded, or in `az_enter_settle`, after which the phase is no longer CLIMB or RAMP); the code comment says so.

**User text (M1).** A DONE run with the test-stop flag showed no reason (`abort_reason` was displayed only in state `aborted`). The zones page status line now adds "Test stopped: <reason>" and the main page run card appends the reason to "the result is flagged: ...". The flag text is true for both causes: "a zone could not reach or hold the test temperature: it stayed pinned at full power or kept falling during the settle or the dwell, possibly a weak or dead element (test stop), so nothing was stored". The HTTP status (`dashboard_format_autotune_status_json`) already carries `abort_reason` in every state, DONE included. The UART status frame sends it only for ABORTED (`uart_bridge_ext_autotune.c`); not changed (the PC tools read an empty reason as no abort). The event log: a DONE with the flag is now logged as a WARN `TUNE_DONE` with the note "test stop" (`autotune_event_severity`, `autotune_event_note`; the 16-byte note cannot hold the reason, which stays in the status). No layout change.

## Data
`data/atheadroom/low_995_summary.txt`, `low_995_tl300s.txt`: low bracket, stated 995 C, sensor and relief on, from a build of this worktree (no source change),
`KILN_OWNERKILN_BRACKET=low KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=3 KILN_TUBE_REAL_STOP=1 KILN_TUBE_TTEST=995 KILN_G1AT_ATONLY=1 KILN_TUBE_CT=1
KILN_ATHIGH_RELIEF=1 KILN_TUBE_TL=1`: DONE at the 16 h cap, settle 8 h 59 min to 12 h 18 min, dwell 3 h 46 min not soaked, all REFUSED [refused_not_soaked].
`hr.py` (per-window h, U, P over an AT-C6 timeline; `KP` sets k'), `fire.py` (when HR-C and HR-R fire on the four AT-C6 rows, thresholds 0.80 and 0.85).
