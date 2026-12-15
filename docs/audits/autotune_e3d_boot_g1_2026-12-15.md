# E3d: guard-1 trips in the bootstrap-only (BOOT) arm (2026-12-15)

Package E3d of `docs/AUTOTUNE_ALL_ZONES_PLAN.md` ("E3 split", Q4, Q5, Q13). Measurement only, host sim only, no firmware
change, no guard margin touched. The coordinator decides the fix (Q13). Harness, scripts and the per-trip CSV:
`docs/audits/autotune_e3d_boot_g1_2026-12-15/` (builds with its own `build.ps1`; not part of the host suite).

## Result in six lines

1. **The S4 BOOT final-hold g1 trips are a property of the S4 test profile, not of the controller in M1.** S4 hands the
   bootstrap PI the final hold with the reading about 25 C below the setpoint (the ramp-lock band). On M1's own schedule
   (150 C/h climb, `hold_now` at the fired zone's reading) the final-dwell g1 count drops from 165 seeds to 9 (RA=1) and
   from 337 to 18 (RA=0), of 520.
2. **Not zero, though.** With candidate (d) (no change) BOOT on M1's schedule still trips: RA=1 171 of 520 seeds
   (g1 88, g3 80, g2 3), RA=0 186 (g1 101, g3 80, g2 5). The g1 seeds by phase are in the table below: the biggest group is
   the **climb** on hold-limited and small under-powered kilns (64 / 57), not the dwell (9 / 18).
3. **The Q13 preferred fix, (a) the hold-entry seed to the b' hold estimate, is the worst candidate:** dwell g1 on 309
   seeds (RA=1) against 9, reach 0.79. The detector's estimate is 0.06 duty below the real hold on average and the first
   10 min of a dwell need about 0.04 more than the steady hold.
4. **(b) Ti from the climb tau changes nothing useful** (dwell g1 10 against 9; fewer settled seeds).
5. **(c) is a straight trade, with no free point:** unwind 0 / 0.15 cuts hold-phase g1 (17 -> 2 / 5 seeds, RA=1) and
   triples the number of dwells that overshoot by more than 5 C (41 -> 151 / 143); unwind 0.5 cuts that to 4 but
   raises hold-phase g1 to 102.
6. **Dead-element canary: unchanged by every candidate.** 1 890 dead-element runs with no earlier trip, all detected,
   93 % by guard 1 (the rest guard 2), at most 9.6 min after the element died; a negative control (guards 1/2's progress
   window disabled) loses all g1/g2 detections.

**Recommendation: (d), no change.** E3e keeps the DEC unwind 0.3 and Ti rule; no hold-entry seed in E3h/E3l; no
`seed_u` use. Q13's "prefer the seed" should be reversed. Details and the one optional step (unwind 0.15) at the end.

## How it was measured

- Harness `e3d_study.c` includes `sim_autotune_ab.c` (its presets, truth, the guard mirror `trace_cb` with the real
  `thermal_guard.c`, ramp_assist and dwell lock) and drives `sim_firing_eval` through the stepwise API. 26 S4 presets, seeds
  1..20, RA=0 and RA=1. Two study hooks were added to `sim_firing_eval.c/.h` (`sfe_inject_element_weak`,
  `sfe_set_zone_ti`); nothing else in the evaluator changed.
- Reproduction check: the `s4` mode of the harness returns the S4 BOOT numbers exactly: RA=0 431 seeds tripped (g1 361 /
  g2 6 / g3 64), RA=1 260 (195 / 1 / 64).
- **M1 schedule** (`m1` mode): BOOT PI (`SFE_BOOT_ADAPT_DEC`, no model, no FF) through
  1. candle 80 C/h to 120 C, 60 min hold;
  2. ramp 1 at 150 C/h to T_cp = T_amb + 0.75 (1105 - T_amb), duty backoff x0.85 per 5 min while the 5 min mean duty
     is above 0.85 (floor 25 %), via `sfe_set_rate`;
  3. checkpoint hold 45 min, then the S2a checkpoint fit on the run's own 10 s trace (u_inf, hold curve, k'_ramp), and
     `aaz_checkpoint_plan` (stop at the checkpoint on a measured hold >= 0.85: the dwell then runs at T_cp);
  4. climb at 150 C/h with the Q4 cap `0.8 k'_ramp (0.9 - u_hold(T))` (floor 0.2 of the rate) toward 1105 C;
  5. the (b') detector (`aaz_gb_*`, 10 min refit, judge from 20 min into the climb, (i) fallback per zone) ends the climb,
     `sfe_hold_now(T = fired zone's last reading, open-ended)`; if it never fires, `hold_now` at 1105 C on arrival;
  6. dwell >= 90 min, ended on `aaz_dwell_balance` soaked + u_inf converged, at most 4 h; `test_stop` as in E3l (10 min
     mean command >= 0.99 while 2 C below the setpoint).
  Real thermal_guard.c is ticked every second; first trip per seed counted per phase (zones are counted once per seed;
  "g1 seeds per phase" counts seeds on which any zone tripped g1 in that phase, so a seed can appear in two phases).
- Kept simple on purpose: the detector is fed the commanded duty (no CT, factor 1), `k'_cold` clamp off (0), the
  checkpoint fit starts at the first sample of the hold when the readings never sit within +-1.5 C of T_cp for 5 min
  (BOOT overshoots T_cp by 5-6 C; flagged `no_band=1`). About 20 s wall per candidate and RA for all 520 seeds, so every number is the full 26 x 20.

## 1. S4 BOOT g1 trips, classified (`boot_s4_g1_trips.csv`, 556 rows)

First trip per seed, g1 only. Columns of the CSV: preset, seed, zone, phase, time, reading, setpoint, error, duty (instant
and 5 min mean), 5 min rate, minutes into the phase, whether the zone had been within 3 C of the setpoint in that phase, cause.

| phase | cause | RA=0 | RA=1 | error C (median) | duty (median) | rate C/min (median) | minutes into phase |
|---|---|---|---|---|---|---|---|
| H2 final hold (1000 C) | **hold-entry deficit**: the ramp-lock lag (25 C, 28 C with the stretch cap) is carried into the hold; the weak-Kp PI creeps in at < 0.5 C/min with duty 0.6-0.86; never within 3 C | 305 | 128 | 23.4 / 25.7 | 0.78 / 0.83 | -0.29 / -0.06 | 7 |
| H2 | **post-arrival sag**: in band, then the unwound integral leaves duty 0.65-0.70 below the hold duty and the reading falls 0.3-2 C/min | 32 | 37 | 5.7 / 5.4 | 0.68 / 0.67 | -0.73 / -0.66 | 11-12 |
| H1 hold (600 C) | hold-entry deficit (same) | 20 | 8 | 23.3 / 25.4 | 0.79 / 0.83 | 0.07 / 0.35 | 6-7 |
| R2 ramp (300 C/h) | ramp lag: error 16-22 C, duty 0.92-1.0, rise 0.36-0.44 C/min | 4 | 20 | 17.2 / 17.7 | 0.99 / 0.97 | 0.44 / 0.36 | 5 |
| R2 | power-limited (duty >= 0.97 for 5 min, `small_tau30_pwr0p7`-class) | 0 | 2 | 28 | 1.0 | 0.45 | 266+ |
| total g1 | | 361 | 195 | | | | |

Other first trips (not g1): g3 64 seeds in R1 at both RA (`small_tau15`, `small_tau15_b20`, `small_tau30_pwr1p5`, 4 of
`small_tau30_b50`), g2 6 / 1 in H2. Presets: RA=0 g1 first trips in 19 of 26 presets (all 20 seeds in 16 of them); RA=1 concentrated in
`small_tau60_pwr0p7`, `hold_1p10`, `hold_1p20`, `hold_1p10_6h` (20 of 20), `big_dead_time_x2` 16, `small_tau30_pwr0p7` 16,
`hold_0p86` 16, `size_3h_3z_pwr0p7` 14, `big_underpowered_top` 11.

Mechanism of the 25 C deficit: S4's second ramp is 300 C/h to a peak that these presets cannot follow; the ramp lock
freezes the schedule once a zone lags 25 C and the hold starts with the reading that far below. At an error of 25 C the
BOOT PI (Kp = 1/(0.04 span), about 0.02 per C) outputs about 0.8, only a little above the hold duty, so the reading
closes at k' (0.8 - u_hold), which is below guard 1's 0.5 C/min over its 5 min window. M1 never enters a hold like that:
`hold_now` sets the setpoint to the fired zone's own reading.

## 2. BOOT on M1's schedule, per phase, candidate (d)

Seeds out of 520 (26 presets x 20), seeds with any zone g1 / g3 in the phase. Phases: candle ramp, candle hold, ramp 1,
checkpoint hold, climb, dwell.

| | tripped | g1 candle / c-hold / ramp1 / cp-hold / climb / dwell | g3 same order | first-trip mix |
|---|---|---|---|---|
| RA=1 | 171 | 0 / 0 / 7 / 8 / 64 / 9 | 80 / 0 / 0 / 0 / 0 / 0 | g1 88, g3 80, g2 3 |
| RA=0 | 186 | 0 / 18 / 2 / 6 / 57 / 18 | 80 / 0 / 0 / 0 / 0 / 0 | g1 101, g3 80, g2 5 |

By cause and preset (RA=1; RA=0 differs by 18 extra `hold_1p10_6h` trips in the candle hold: the 6 h kiln lags 15 C at the end of
the 80 C/h ramp, enters the 120 C hold 14.6 C low and creeps at 0.41 C/min, the same hold-entry deficit as in S4):

- **climb g1, 64 seeds:** `hold_1p10` 19, `hold_1p20` 20, `hold_1p10_6h` 13 (+7 in ramp 1), `small_tau30_pwr0p7` 8,
  `small_tau60_pwr0p7` 4. Trip at 840-850 C (903-1022 C for the small kilns), 3.6-4.4 C below the setpoint (6.6-8.2 C for the small
  kilns), duty 0.85-0.9 (0.65-0.74 for the small kilns), rise 0.26-0.44 C/min against the 0.5 C/min floor. These are kilns running out of power: below 900 C the slow-climb
  relief does not apply. No hold-entry candidate touches this group; raising the Q4 floor from 0.2 to 0.3 / 0.4 / 0.5 of the
  rate moved it only 64 -> 64 / 60 / 57 seeds, with `test_stop` 3 -> 3 / 5 / 16 (RA=1).
- **checkpoint hold g1, 8 seeds:** all `small_tau30_pwr0p7`, the unwind sag at the ramp-1 to checkpoint transition.
- **dwell g1, 9 seeds:** `small_tau60_pwr0p7` 4 (sag), `big_underpowered_top` 2 and `big_uneven_power70` 2 (a zone enters
  the hold 8-12 C below the fired zone's reading and cannot close at > 0.4 C/min with duty 0.88), `size_20min_1z` 1; plus
  3 g2 trips on `size_20min_1z` (the wrong-direction second window after overshoot recovery).
- **g3, 80 seeds, all in the candle ramp:** `small_tau15`, `small_tau15_b20`, `small_tau30_b50`, `small_tau30_pwr1p5`, 20 of
  20 each; a cold-start overshoot of 40-50 C past a 35-42 C setpoint on small fast kilns (bootstrap kick). It is the same
  as S4's 64 g3 in R1, is identical for every candidate, and is not a hold effect.
- **g3 on the coast after hold-now: 0 of 520 for every candidate, both RA.**

## 3. Candidates

All seeds shared the same candle, ramp 1, checkpoint and climb (the candidates act at hold entry or at the unwinds), which is
why the climb and ramp-1 columns are equal across (a), (b), (d). "over" is the smoothed (300 s) reading minus setpoint
over the dwell, worst zone; "dip" the worst post-arrival smoothed shortfall; "end" counts seeds whose worst zone is still more than
2 C over / under at the end of the dwell; "settled" is seeds that stay inside +-2 C for the last 10+ min, with the median time to
settle. Over and under are side by side, as the owner counts both.

**RA=1** (firmware default)

| candidate | tripped | g1 seeds per phase candle/c-hold/ramp1/cp-hold/climb/dwell | g3 | ramp RMS C | reach | dwell over: mean / p90 / seeds > 5 C | dip: mean / p90 | end: over / under seeds | settled / median min | test_stop |
|---|---|---|---|---|---|---|---|---|---|---|
| **(d) none** (unwind 0.3, Ti DEC) | 171 | 0/0/7/8/64/9 | 80 (candle) | 9.60 | 0.990 | 2.48 / 4.87 / 41 | 1.05 / 2.39 | 91 / 14 | 348 / 24 | 3 |
| (c) unwind 0 | 156 | 0/0/8/0/66/2 | 80 | 9.24 | 0.987 | 4.12 / 7.91 / 151 | 0.95 / 2.16 | 182 / 12 | 278 / 58 | 7 |
| (c) unwind 0.15 (extra point) | 159 | 0/0/8/0/66/5 | 80 | 9.40 | 0.990 | 3.30 / 6.44 / 143 | 1.01 / 2.26 | 151 / 11 | 321 / 44 | 5 |
| (c) unwind 0.5 | 287 | 0/0/8/60/64/42 | 80 | 9.94 | 0.977 | 1.58 / 3.22 / 4 | 1.18 / 2.56 | 11 / 26 | 443 / 35 | 2 |
| (a) seed = b' hold estimate | 479 | 0/0/7/8/64/309 | 80 | 9.60 | 0.787 | -0.44 / 1.32 / 1 | 2.01 / 4.47 | 1 / 254 | 233 / 41 | 0 |
| (b) Ti = climb tau, [600, 7200] s | 173 | 0/0/7/8/64/10 | 80 | 9.60 | 0.983 | 2.62 / 5.47 / 121 | 1.04 / 2.33 | 175 / 21 | 282 / 22 | 3 |

**RA=0**

| candidate | tripped | g1 seeds per phase | g3 | ramp RMS C | reach | dwell over: mean / p90 / seeds > 5 C | dip: mean / p90 | end: over / under | settled / median min | test_stop |
|---|---|---|---|---|---|---|---|---|---|---|
| **(d) none** | 186 | 0/18/2/6/57/18 | 80 | 9.55 | 0.992 | 2.51 / 4.95 / 41 | 1.07 / 2.34 | 92 / 9 | 349 / 28 | 0 |
| (c) unwind 0 | 150 | 0/0/9/0/58/3 | 80 | 9.20 | 0.983 | 4.17 / 7.92 / 151 | 0.97 / 2.09 | 180 / 15 | 272 / 59 | 9 |
| (c) unwind 0.15 | 160 | 0/0/9/3/63/5 | 80 | 9.37 | 0.990 | 3.24 / 6.35 / 143 | 0.96 / 2.16 | 147 / 16 | 321 / 46 | 5 |
| (c) unwind 0.5 | 299 | 0/0/8/67/60/55 | 80 | 9.98 | 0.967 | 1.63 / 3.19 / 6 | 1.15 / 2.56 | 11 / 39 | 439 / 38 | 3 |
| (a) seed = b' hold estimate | 484 | 0/18/2/6/57/310 | 80 | 9.55 | 0.802 | -0.47 / 1.30 / 1 | 1.97 / 3.56 | 7 / 253 | 230 / 42 | 0 |
| (b) Ti = climb tau | 187 | 0/18/2/6/57/19 | 80 | 9.55 | 0.977 | 2.56 / 5.54 / 120 | 1.04 / 2.27 | 180 / 25 | 274 / 18 | 0 |

How to read it:

- **(a) fails for a measurable reason.** Mean duty seeded: 0.58. Mean steady hold (sim truth): 0.64. Mean duty the unchanged
  controller actually runs in the first 10 min of the dwell: 0.68, in the last 10 min 0.64. So the estimate is about 0.06 low
  and the kiln needs about 0.04 more than the steady hold while the walls finish soaking; a seed at 0.58 starts the hold
  0.10 short, the weak integral (Ti up to 3600 s) cannot close it, the reading falls 1-1.6 C/min at duty 0.6-0.65 and
  guard 1 trips (298 sag trips of the 313 hold g1 seeds). It is a real undershoot, not a guard artefact: 254 seeds end more
  than 2 C under, reach drops to 0.79.
- **(b)** gives the same trips as (d) and fewer settled seeds (282 against 348 at RA=1, 274 against 349 at RA=0) with a
  longer overshoot tail (seeds over 5 C 121 against 41), so it is not worth a rule. (The [600, 7200] s clamp is my choice; a
  Ti at the 3600 s DEC value is by definition (d).)
- **(c)** monotone: less unwind removes the sag trips (hold-phase g1 17 -> 5 -> 2 seeds for 0.3 -> 0.15 -> 0, RA=1) and pays in overshoot
  (mean 2.5 -> 3.3 -> 4.1 C, seeds over 5 C 41 -> 143 -> 151) and in slower settling; more unwind (0.5) does the reverse
  (overshoot 1.6 C, 4 seeds over 5 C, but 102 hold-phase g1 seeds). The middle value 0.3 is where the over count is still
  low and the trips are already few. Candidate (c) 0 also adds `test_stop` runs.
- Ramp RMS and reach are equal for (a), (b), (d) by construction; (c) moves them through the unwind at the ramp 1 -> checkpoint
  transition and the climb restart.

## 4. Dead-element canary

Zone 0's element is set to 0 W with `sfe_inject_element_weak`, either 30 min into the dwell (mode 1) or at `hold_now` (mode 2),
5 seeds x 26 presets x RA 0/1, on each candidate; only runs with no trip before the kill count (a candidate that trips on its
own before the kill leaves no canary run). Counted: first trip of zone 0 after the kill.

| candidate | runs with no earlier trip | detected | by guard 1 | missed | minutes to trip (median range over the 4 cells) | slowest |
|---|---|---|---|---|---|---|
| (d) | 352 | 352 | 335 | 0 | 6.4-6.6 | 9.1 |
| (c) unwind 0 | 375 | 375 | 338 | 0 | 6.5-6.9 | 9.1 |
| (c) unwind 0.15 | 363 | 363 | 329 | 0 | 6.5-6.7 | 8.9 |
| (c) unwind 0.5 | 253 | 253 | 235 | 0 | 6.5-6.9 | 9.0 |
| (a) | 197 | 197 | 196 | 0 | 6.9-7.5 | 9.6 |
| (b) | 350 | 350 | 330 | 0 | 6.4-6.6 | 9.2 |

Every dead element is caught, mainly by guard 1 (the remainder guard 2, falling at > 1 C/min), within 9.6 min, with no
candidate slower than (d) by more than 1 min. (a) has only 10 eligible runs in mode 1 because it trips on the sag before
the kill: that cell proves nothing for (a), mode 2 does (87-90 detected).

Negative control (`E3D_NOG1=1`, guards 1/2's progress window never opens, 440 eligible runs on (d)): 0 detections by guard 1
or 2; the element is then found only by guard 4 (drift) after 16 min (median), 22.9 min worst. So the canary can fail and it
does when guard 1 is weakened. Guards were not changed in any candidate.

## 5. Caveats

- Host sim, no noise on the readings, no CT (factor 1), supply walk 2 %. The (b') detector runs on the commanded duty of a BOOT
  PI whose ripple is 1 s tick sampled; the 10 s mean is what is fed.
- The checkpoint fit begins at the hold's first sample when the readings never sit within 1.5 C for 5 min (flagged; most runs).
- A seed's metrics keep running after a trip (the sim does not stop); the over/under columns therefore describe the
  controller, not the aborted run. Trip counts are first trips.
- `test_stop` here is counted on the dwell only (command >= 0.99 for 10 min, 2 C below the setpoint).
- 20 seeds per preset: a difference of a few seeds in a single preset is noise. The conclusions rest on the pooled counts
  and on effects of 30 seeds or more (the (a), (c) 0.5 and over-5 C rows).
- The sag and entry-deficit split in section 2 uses "within 3 C earlier in the phase" as the discriminator; the hold-limited
  presets (the climb group) are the same kilns that also lose ORACLE margin in S4 (`hold_1p10_6h`).

## 6. Recommendation

1. **Keep (d).** E3e implements the DEC unwind 0.3 and Ti as written. Do not add a hold-entry seed to E3h/E3l (E3h's `seed_u`
   stays an unused option or is dropped), do not add a Ti rule. This reverses Q13's preference for the seed, on measured data.
2. **Retire the S4 BOOT final-hold g1 count as a measure of the bootstrap.** 136 of the 195 RA=1 g1 trips (128 in H2, 8 in H1)
   are the hold-entry deficit that M1 does not produce, and 37 more are H2 sag; on M1's schedule the dwell has 9 g1 seeds. The S4
   profile's 300 C/h approach into a 25 C lag is the cause.
3. **Residual BOOT aborts on M1's schedule** (RA=1: 64 climb, 8 checkpoint-hold, 9 dwell, 7 ramp-1 g1 seeds; 80 candle g3) are
   under-powered or small-fast kilns. No controller-side change on the list removes the climb group or the g3 group, so these
   are the "a kiln may end in an abort" cases of the plan's Risks, to be counted in E3q, not fixed here.
   - the **candle g3** (80 seeds, 4 small presets) is a bootstrap cold-start overshoot and belongs to E3e's cold cap
     (measure it there);
   - the **climb g1** group meets guard 1's 0.5 C/min floor at a hold of about 0.85-0.9: the lever, if the owner wants one, is
     the Q4 rate floor or an earlier cp-stop, not a gain; raising the floor to 0.4 moves 4 seeds out of 520 (64 -> 60) and `test_stop` 3 -> 5.
4. **Optional, if the coordinator wants fewer hold-phase aborts and accepts more overshoot:** unwind 0.15 (not 0) is the
   only point that keeps overshoot moderate: hold-phase g1 17 -> 5 seeds (RA=1; 24 -> 8 at RA=0) for +0.8 C mean dwell
   overshoot and 143 against 41 seeds over 5 C. It costs a re-pin of the S3 bootstrap and S4 baseline, so it is only worth it
   if the owner counts a lost run (autotune ends in an abort) as worse than 1 C of dwell overshoot. Not recommended as
   the default on these numbers.

## Reproduce

```
powershell -ExecutionPolicy Bypass -File docs\audits\autotune_e3d_boot_g1_2026-12-15\build.ps1
e3d_study s4 <ra> 20                 # section 1
e3d_study m1 <ra> <d|c0|c1|c5|a|b> 20  # sections 2-3 (E3D_FLOOR=0.3|0.4|0.5 for the rate floor)
e3d_study dead <ra> <cand> 5 <1|2>     # section 4 (E3D_NOG1=1 for the negative control)
```
`runall.sh`, `rundead.sh`, `an_*.py`, `mk_*.py` in the same directory produce the tables above from the output files.
