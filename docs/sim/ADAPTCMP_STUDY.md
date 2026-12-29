# ADAPTCMP: does continuous tuning make firings better?

Simulation study only. No shipped code changed. Base commit 99c0b689a.

## Question

Continuous tuning (`firmware/KilnFW/App/drivers/control/adaptive_tune*.c`) runs at the end of a firing
(`adaptive_tune_run_end()`), corrects a zone's stored gain K from settled holds, rescales Kp/Ki/Kd by
K_old/K_new, and feeds a weak-element warning. An accepted autotune switches it on. Is a firing better
with it than with the all-zones autotune's gains and model alone?

## Short answer

- On every prescribed sequence (a to i, five plants, 56 ON/OFF pairs) learning ON gives results identical
  to OFF to the last digit. The learner never wrote anything.
- No firing was worse with learning ON by more than 0.1 cone (0 of 65 pairs). None was better either.
- Where it does act (best-case sequence: three 1 h soaks per firing, no ramp stretch) it converges in 4 to 6
  firings and then stops. It does not keep walking. But the cone error did not improve, and with K +30%
  or K -30% start values it is slightly worse (up to 0.07 cone).
- The weak-element warning (stored K / autotune K below 0.7) never fired in any ON run, including a
  sequence that ages the elements by 30%. A measure-only version (raw fit against the baseline) false-alarms on healthy kilns.
- Recommendation: see the end. Change a named rule (harvest conditions), and until then keep as is.

## Method

- Harness: `firmware/KilnFW/App/test/sim_adaptcmp.c`, built on `sim_realexec.c`. The real
  `executor_task_entry()` runs once per simulated second, with the real learner. Test-only changes in
  `test_profile_executor_prestart.c` let the config stand-ins persist what the learner (and Accept) write: model K, tau, dead
  time, PID gains, baseline K, coupling cells. Defaults are unchanged for the other tests.
- Production order: at the end of a firing the executor's DONE branch runs and calls
  `adaptive_tune_run_end()` (3 extra ticks after the end). The next firing starts from the stored values.
- Proof row (small 3-zone, ladder, K +30%, learning ON): firing 1's run end moved K 3928.6 to 3664.9 and
  Kp 0.01613 to 0.01729, Ki 6.62e-5 to 7.10e-5. Firing 2's start line printed `zone 0 pid_cfg kp 0.01729 ki 0.0000710`
  and its K before was 3664.9. Reproduce with `ADC_FILE=small3 ADC_SEQ=qp ADC_LEARN=1`.
- Firing 0 is identical in both arms in all 65 pairs, so there is no leak across arms.
- Per firing seeds are the same in both arms (`RX_SEED` 0x1234567 + 1000*k, supply noise on).
- Start values are stored autotune results, saved the way Accept saves them (model K/tau/dead, PID gains,
  baseline K = K stored by Accept):
  - ownerkiln3: `docs/sim/data/at_ownerkiln3/results/at_rows.jsonl` key `base|cold|5|0|nom`;
  - large 3-zone: `rtclosed_plants/R_0_33000.txt` (owner_real nominal, mass x1.5);
  - small 3-zone: `rtclosed_plants/R_1_22000.txt` (fast variant, light mass);
  - one-zone large and small: `onezone/reh_v0_c44000.txt` and `reh_v0_c22000.txt`.
  No new autotune was run. "Large" and "small" mean thermal mass and variant; all plants have the same power.
- Sequences, 8 firings each: a cone 6 repeated; b alternating cone 04 (hold 20) and cone 6 (hold 10);
  c cone 10 (not ownerkiln3, it cannot reach it); d no hold; e load ladder empty to full (CT x1.0 to x1.35);
  f elements aging to 30% less power over 8 firings; gp/gm K start +30%/-30% (gains scaled 1/K);
  h1 zone 0 thermocouple +5 C; h2 momentary thermocouple drop at firing 3; i firing 3 stopped early.
- Extra "ladder" sequences (q, qp, qm, qf = q with K +30%, K -30%, aging) give the learner its best case:
  each firing has three 1 h soaks (500, 800, 1100 C) and slow ramps, so there is no ramp stretch.
- Data: `docs/sim/data/adaptcmp/rows/` (130 files), tables from `adaptcmp_tables.py`.

## Why it is inert in the standard sequences

ON-arm zone-firing outcomes (count of zone-firings by the reason nothing was written):

| plant | stretched | fewer than 4 observations | duty spread too small | fit implausible (>5x) | stopped/faulted | still gathering | applied |
|---|---|---|---|---|---|---|---|
| ownerkiln3 | 228 | 0 | 0 | 0 | 9 | 3 | 0 |
| large3 | 276 | 13 | 15 | 0 | 3 | 0 | 5 |
| small3 | 81 | 189 | 17 | 13 | 3 | 0 | 9 |
| oz22 | 2 | 74 | 5 | 6 | 1 | 0 | 0 |
| oz44 | 79 | 9 | 10 | 5 | 1 | 0 | 0 |

(Applied counts come from the ladder extras.) Most firings are excluded because they stretch by more than 10%
of plan (ramp lock plus arrival wait). The ring still fills, but a 10 min peak hold rarely passes the settle
(180 s, slope) and duty-stability gates, so a firing yields 0 to 2 observations; the plan needs 4 with duty spread >= 0.05.

## Results

Cone errors are signed, end of hold, per zone. Full tables follow.

### All sequences (per zone: worst, final)

### main

| plant | sequence | arm | end error (cone) | worst over | worst under | faults | unfinished | mean h | firings |
|---|---|---|---|---|---|---|---|---|---|
| ownerkiln3 (3 zones) | a cone 6 x8 | OFF | -0.11 / +0.15 / -0.38 | -0.10 / +0.16 / -0.37 | -0.12 / +0.13 / -0.39 | 0 | 0 | 19.8 | 8 |
| ownerkiln3 (3 zones) | a cone 6 x8 | ON | -0.11 / +0.15 / -0.38 | -0.10 / +0.16 / -0.37 | -0.12 / +0.13 / -0.39 | 0 | 0 | 19.8 | 8 |
| ownerkiln3 (3 zones) | b alt 04/6 | OFF | -0.11 / +0.15 / -0.38 | +0.23 / +0.22 / +0.08 | -0.12 / -0.03 / -0.39 | 0 | 0 | 15.8 | 8 |
| ownerkiln3 (3 zones) | b alt 04/6 | ON | -0.11 / +0.15 / -0.38 | +0.23 / +0.22 / +0.08 | -0.12 / -0.03 / -0.39 | 0 | 0 | 15.8 | 8 |
| ownerkiln3 (3 zones) | d no hold | OFF | -0.12 / +0.14 / -0.38 | +0.06 / +0.14 / -0.07 | -0.12 / +0.09 / -0.38 | 0 | 0 | 15.5 | 8 |
| ownerkiln3 (3 zones) | d no hold | ON | -0.12 / +0.14 / -0.38 | +0.06 / +0.14 / -0.07 | -0.12 / +0.09 / -0.38 | 0 | 0 | 15.5 | 8 |
| ownerkiln3 (3 zones) | e load | OFF | -0.13 / +0.17 / -0.40 | -0.11 / +0.18 / -0.37 | -0.13 / +0.13 / -0.40 | 0 | 0 | 19.3 | 8 |
| ownerkiln3 (3 zones) | e load | ON | -0.13 / +0.17 / -0.40 | -0.11 / +0.18 / -0.37 | -0.13 / +0.13 / -0.40 | 0 | 0 | 19.3 | 8 |
| ownerkiln3 (3 zones) | f aging | OFF | -5.23 / -4.82 / -5.19 | -0.11 / +0.18 / -0.38 | -5.23 / -4.82 / -5.19 | 0 | 1 | 24.1 | 8 |
| ownerkiln3 (3 zones) | f aging | ON | -5.23 / -4.82 / -5.19 | -0.11 / +0.18 / -0.38 | -5.23 / -4.82 / -5.19 | 0 | 1 | 24.1 | 8 |
| ownerkiln3 (3 zones) | g K+30% | OFF | -0.10 / +0.13 / -0.36 | -0.09 / +0.15 / -0.35 | -0.11 / +0.11 / -0.36 | 0 | 0 | 21.6 | 8 |
| ownerkiln3 (3 zones) | g K+30% | ON | -0.10 / +0.13 / -0.36 | -0.09 / +0.15 / -0.35 | -0.11 / +0.11 / -0.36 | 0 | 0 | 21.6 | 8 |
| ownerkiln3 (3 zones) | g K-30% | OFF | -2.91 / -2.82 / -3.07 | -0.12 / +0.17 / -0.38 | -3.01 / -2.93 / -3.18 | 2 | 0 | 16.0 | 8 |
| ownerkiln3 (3 zones) | g K-30% | ON | -2.91 / -2.82 / -3.07 | -0.12 / +0.17 / -0.38 | -3.01 / -2.93 / -3.18 | 2 | 0 | 16.0 | 8 |
| ownerkiln3 (3 zones) | h TC +5 C | OFF | -0.18 / -0.02 / -0.44 | +0.07 / +0.08 / -0.06 | -0.18 / -0.03 / -0.44 | 0 | 0 | 16.0 | 8 |
| ownerkiln3 (3 zones) | h TC +5 C | ON | -0.18 / -0.02 / -0.44 | +0.07 / +0.08 / -0.06 | -0.18 / -0.03 / -0.44 | 0 | 0 | 16.0 | 8 |
| ownerkiln3 (3 zones) | h TC drop | OFF | -0.11 / +0.15 / -0.38 | -0.10 / +0.16 / -0.37 | -0.12 / +0.13 / -0.39 | 0 | 0 | 19.8 | 8 |
| ownerkiln3 (3 zones) | h TC drop | ON | -0.11 / +0.15 / -0.38 | -0.10 / +0.16 / -0.37 | -0.12 / +0.13 / -0.39 | 0 | 0 | 19.8 | 8 |
| ownerkiln3 (3 zones) | i stopped | OFF | -0.11 / +0.15 / -0.38 | -0.10 / +0.16 / -0.37 | -0.12 / +0.13 / -0.39 | 0 | 1 | 19.8 | 8 |
| ownerkiln3 (3 zones) | i stopped | ON | -0.11 / +0.15 / -0.38 | -0.10 / +0.16 / -0.37 | -0.12 / +0.13 / -0.39 | 0 | 1 | 19.8 | 8 |
| large 3-zone (x1.5 mass) | a cone 6 x8 | OFF | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | 0 | 0 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | a cone 6 x8 | ON | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | 0 | 0 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | b alt 04/6 | OFF | -0.02 / -0.01 / -0.01 | -0.01 / -0.00 / -0.01 | -0.03 / -0.02 / -0.03 | 0 | 0 | 10.3 | 8 |
| large 3-zone (x1.5 mass) | b alt 04/6 | ON | -0.02 / -0.01 / -0.01 | -0.01 / -0.00 / -0.01 | -0.03 / -0.02 / -0.03 | 0 | 0 | 10.3 | 8 |
| large 3-zone (x1.5 mass) | c cone 10 | OFF | -0.02 / -0.01 / -0.02 | +0.13 / +0.15 / +0.13 | -0.02 / -0.01 / -0.02 | 0 | 0 | 14.9 | 8 |
| large 3-zone (x1.5 mass) | c cone 10 | ON | -0.02 / -0.01 / -0.02 | +0.13 / +0.15 / +0.13 | -0.02 / -0.01 / -0.02 | 0 | 0 | 14.9 | 8 |
| large 3-zone (x1.5 mass) | d no hold | OFF | -0.03 / -0.01 / -0.02 | -0.02 / -0.01 / -0.01 | -0.03 / -0.01 / -0.02 | 0 | 0 | 10.2 | 8 |
| large 3-zone (x1.5 mass) | d no hold | ON | -0.03 / -0.01 / -0.02 | -0.02 / -0.01 / -0.01 | -0.03 / -0.01 / -0.02 | 0 | 0 | 10.2 | 8 |
| large 3-zone (x1.5 mass) | e load | OFF | -0.12 / -0.02 / -0.03 | -0.02 / -0.01 / -0.01 | -0.12 / -0.03 / -0.03 | 0 | 0 | 11.4 | 8 |
| large 3-zone (x1.5 mass) | e load | ON | -0.12 / -0.02 / -0.03 | -0.02 / -0.01 / -0.01 | -0.12 / -0.03 / -0.03 | 0 | 0 | 11.4 | 8 |
| large 3-zone (x1.5 mass) | f aging | OFF | -0.08 / +0.26 / -0.20 | -0.02 / +0.26 / -0.01 | -0.49 / -0.02 / -0.24 | 0 | 0 | 12.3 | 8 |
| large 3-zone (x1.5 mass) | f aging | ON | -0.08 / +0.26 / -0.20 | -0.02 / +0.26 / -0.01 | -0.49 / -0.02 / -0.24 | 0 | 0 | 12.3 | 8 |
| large 3-zone (x1.5 mass) | g K+30% | OFF | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | 0 | 0 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | g K+30% | ON | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | 0 | 0 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | g K-30% | OFF | -0.02 / -0.01 / -0.04 | +0.00 / +0.01 / -0.02 | -0.02 / -0.01 / -0.05 | 0 | 0 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | g K-30% | ON | -0.02 / -0.01 / -0.04 | +0.00 / +0.01 / -0.02 | -0.02 / -0.01 / -0.05 | 0 | 0 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | h TC +5 C | OFF | -0.17 / -0.01 / -0.01 | -0.17 / -0.00 / -0.01 | -0.21 / -0.03 / -0.04 | 0 | 0 | 10.3 | 8 |
| large 3-zone (x1.5 mass) | h TC +5 C | ON | -0.17 / -0.01 / -0.01 | -0.17 / -0.00 / -0.01 | -0.21 / -0.03 / -0.04 | 0 | 0 | 10.3 | 8 |
| large 3-zone (x1.5 mass) | h TC drop | OFF | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | 0 | 0 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | h TC drop | ON | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | 0 | 0 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | i stopped | OFF | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | 0 | 1 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | i stopped | ON | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | -0.02 / -0.01 / -0.01 | 0 | 1 | 10.1 | 8 |
| large 3-zone (x1.5 mass) | q ladder | OFF | +0.09 / +0.11 / +0.09 | +0.09 / +0.11 / +0.09 | +0.03 / +0.04 / +0.03 | 0 | 0 | 23.8 | 8 |
| large 3-zone (x1.5 mass) | q ladder | ON | +0.07 / +0.09 / +0.08 | +0.09 / +0.10 / +0.09 | +0.03 / +0.04 / +0.03 | 0 | 0 | 23.8 | 8 |
| large 3-zone (x1.5 mass) | q ladder K+30% | OFF | +0.03 / +0.04 / +0.03 | +0.03 / +0.04 / +0.03 | +0.01 / +0.03 / +0.01 | 0 | 0 | 23.7 | 8 |
| large 3-zone (x1.5 mass) | q ladder K+30% | ON | +0.09 / +0.11 / +0.10 | +0.09 / +0.11 / +0.10 | +0.01 / +0.03 / +0.02 | 0 | 0 | 23.8 | 8 |
| large 3-zone (x1.5 mass) | q ladder K-30% | OFF | +0.10 / +0.11 / +0.03 | +0.10 / +0.11 / +0.03 | +0.07 / +0.08 / +0.02 | 0 | 0 | 23.9 | 8 |
| large 3-zone (x1.5 mass) | q ladder K-30% | ON | +0.10 / +0.11 / +0.03 | +0.10 / +0.11 / +0.03 | +0.07 / +0.08 / +0.02 | 0 | 0 | 23.9 | 8 |
| large 3-zone (x1.5 mass) | q ladder + aging | OFF | +0.14 / +0.29 / -0.17 | +0.14 / +0.29 / +0.05 | -0.28 / +0.02 / -0.24 | 0 | 0 | 23.8 | 8 |
| large 3-zone (x1.5 mass) | q ladder + aging | ON | +0.14 / +0.29 / -0.17 | +0.14 / +0.29 / +0.05 | -0.30 / +0.00 / -0.25 | 0 | 0 | 23.8 | 8 |
| small 3-zone (fast) | a cone 6 x8 | OFF | +0.34 / +0.38 / +0.36 | +0.79 / +0.82 / +0.80 | +0.34 / +0.38 / +0.36 | 0 | 0 | 9.7 | 8 |
| small 3-zone (fast) | a cone 6 x8 | ON | +0.34 / +0.38 / +0.36 | +0.79 / +0.82 / +0.80 | +0.34 / +0.38 / +0.36 | 0 | 0 | 9.7 | 8 |
| small 3-zone (fast) | b alt 04/6 | OFF | +0.34 / +0.38 / +0.36 | +0.77 / +0.79 / +0.77 | +0.00 / +0.03 / +0.02 | 0 | 0 | 10.0 | 8 |
| small 3-zone (fast) | b alt 04/6 | ON | +0.34 / +0.38 / +0.36 | +0.77 / +0.79 / +0.77 | +0.00 / +0.03 / +0.02 | 0 | 0 | 10.0 | 8 |
| small 3-zone (fast) | c cone 10 | OFF | +0.03 / +0.07 / +0.05 | +0.08 / +0.13 / +0.10 | +0.02 / +0.07 / +0.04 | 0 | 0 | 14.8 | 8 |
| small 3-zone (fast) | c cone 10 | ON | +0.03 / +0.07 / +0.05 | +0.08 / +0.13 / +0.10 | +0.02 / +0.07 / +0.04 | 0 | 0 | 14.8 | 8 |
| small 3-zone (fast) | d no hold | OFF | +0.24 / +0.27 / +0.26 | +0.24 / +0.27 / +0.26 | +0.09 / +0.13 / +0.12 | 0 | 0 | 9.6 | 8 |
| small 3-zone (fast) | d no hold | ON | +0.24 / +0.27 / +0.26 | +0.24 / +0.27 / +0.26 | +0.09 / +0.13 / +0.12 | 0 | 0 | 9.6 | 8 |
| small 3-zone (fast) | e load | OFF | -0.02 / -0.00 / -0.01 | +0.79 / +0.82 / +0.80 | -0.02 / -0.01 / -0.01 | 0 | 0 | 9.5 | 8 |
| small 3-zone (fast) | e load | ON | -0.02 / -0.00 / -0.01 | +0.79 / +0.82 / +0.80 | -0.02 / -0.01 / -0.01 | 0 | 0 | 9.5 | 8 |
| small 3-zone (fast) | f aging | OFF | -0.03 / -0.02 / -0.02 | +0.79 / +0.82 / +0.80 | -0.03 / -0.02 / -0.02 | 0 | 0 | 9.6 | 8 |
| small 3-zone (fast) | f aging | ON | -0.03 / -0.02 / -0.02 | +0.79 / +0.82 / +0.80 | -0.03 / -0.02 / -0.02 | 0 | 0 | 9.6 | 8 |
| small 3-zone (fast) | g K+30% | OFF | -0.00 / +0.02 / +0.00 | +0.03 / +0.06 / +0.04 | -0.00 / +0.02 / -0.00 | 0 | 0 | 9.2 | 8 |
| small 3-zone (fast) | g K+30% | ON | -0.00 / +0.02 / +0.00 | +0.03 / +0.06 / +0.04 | -0.00 / +0.02 / -0.00 | 0 | 0 | 9.2 | 8 |
| small 3-zone (fast) | g K-30% | OFF | +0.59 / +0.62 / +0.52 | +0.80 / +0.83 / +0.73 | +0.58 / +0.62 / +0.51 | 0 | 0 | 9.7 | 8 |
| small 3-zone (fast) | g K-30% | ON | +0.59 / +0.62 / +0.52 | +0.80 / +0.83 / +0.73 | +0.58 / +0.62 / +0.51 | 0 | 0 | 9.7 | 8 |
| small 3-zone (fast) | h TC +5 C | OFF | +0.41 / +0.75 / +0.74 | +0.41 / +0.76 / +0.74 | -0.14 / +0.06 / +0.06 | 0 | 0 | 9.9 | 8 |
| small 3-zone (fast) | h TC +5 C | ON | +0.41 / +0.75 / +0.74 | +0.41 / +0.76 / +0.74 | -0.14 / +0.06 / +0.06 | 0 | 0 | 9.9 | 8 |
| small 3-zone (fast) | h TC drop | OFF | +0.34 / +0.38 / +0.36 | +0.79 / +0.82 / +0.80 | +0.26 / +0.29 / +0.27 | 0 | 0 | 9.6 | 8 |
| small 3-zone (fast) | h TC drop | ON | +0.34 / +0.38 / +0.36 | +0.79 / +0.82 / +0.80 | +0.26 / +0.29 / +0.27 | 0 | 0 | 9.6 | 8 |
| small 3-zone (fast) | i stopped | OFF | +0.34 / +0.38 / +0.36 | +0.79 / +0.82 / +0.80 | +0.34 / +0.38 / +0.36 | 0 | 1 | 9.7 | 8 |
| small 3-zone (fast) | i stopped | ON | +0.34 / +0.38 / +0.36 | +0.79 / +0.82 / +0.80 | +0.34 / +0.38 / +0.36 | 0 | 1 | 9.7 | 8 |
| small 3-zone (fast) | q ladder | OFF | +0.09 / +0.12 / +0.11 | +0.15 / +0.18 / +0.17 | +0.07 / +0.11 / +0.09 | 0 | 0 | 24.4 | 8 |
| small 3-zone (fast) | q ladder | ON | +0.09 / +0.13 / +0.12 | +0.14 / +0.17 / +0.16 | +0.09 / +0.12 / +0.10 | 0 | 0 | 24.4 | 8 |
| small 3-zone (fast) | q ladder K+30% | OFF | +0.03 / +0.06 / +0.04 | +0.09 / +0.12 / +0.10 | +0.03 / +0.06 / +0.04 | 0 | 0 | 24.3 | 8 |
| small 3-zone (fast) | q ladder K+30% | ON | +0.09 / +0.13 / +0.11 | +0.10 / +0.13 / +0.12 | +0.03 / +0.06 / +0.04 | 0 | 0 | 24.3 | 8 |
| small 3-zone (fast) | q ladder K-30% | OFF | +0.11 / +0.15 / +0.04 | +0.15 / +0.19 / +0.09 | +0.10 / +0.14 / +0.03 | 0 | 0 | 23.3 | 8 |
| small 3-zone (fast) | q ladder K-30% | ON | +0.14 / +0.18 / +0.07 | +0.15 / +0.19 / +0.09 | +0.10 / +0.14 / +0.03 | 0 | 0 | 23.3 | 8 |
| small 3-zone (fast) | q ladder + aging | OFF | -0.01 / -0.01 / -0.01 | +0.14 / +0.17 / +0.15 | -0.01 / -0.01 / -0.01 | 0 | 0 | 24.1 | 8 |
| small 3-zone (fast) | q ladder + aging | ON | -0.01 / -0.00 / -0.01 | +0.14 / +0.17 / +0.15 | -0.01 / -0.00 / -0.01 | 0 | 0 | 24.1 | 8 |
| one-zone, 22000 | a cone 6 x8 | OFF | -0.05 | -0.05 | -0.05 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | a cone 6 x8 | ON | -0.05 | -0.05 | -0.05 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | b alt 04/6 | OFF | -0.05 | -0.05 | -0.09 | 0 | 0 | 9.5 | 8 |
| one-zone, 22000 | b alt 04/6 | ON | -0.05 | -0.05 | -0.09 | 0 | 0 | 9.5 | 8 |
| one-zone, 22000 | c cone 10 | OFF | -0.06 | -0.06 | -0.08 | 0 | 0 | 14.6 | 8 |
| one-zone, 22000 | c cone 10 | ON | -0.06 | -0.06 | -0.08 | 0 | 0 | 14.6 | 8 |
| one-zone, 22000 | d no hold | OFF | +0.01 | +0.02 | +0.01 | 0 | 0 | 9.4 | 8 |
| one-zone, 22000 | d no hold | ON | +0.01 | +0.02 | +0.01 | 0 | 0 | 9.4 | 8 |
| one-zone, 22000 | e load | OFF | -0.07 | -0.05 | -0.07 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | e load | ON | -0.07 | -0.05 | -0.07 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | f aging | OFF | +0.39 | +0.39 | -0.10 | 0 | 0 | 9.5 | 8 |
| one-zone, 22000 | f aging | ON | +0.39 | +0.39 | -0.10 | 0 | 0 | 9.5 | 8 |
| one-zone, 22000 | g K+30% | OFF | -0.06 | -0.06 | -0.06 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | g K+30% | ON | -0.06 | -0.06 | -0.06 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | g K-30% | OFF | -0.07 | -0.05 | -0.07 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | g K-30% | ON | -0.07 | -0.05 | -0.07 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | h TC +5 C | OFF | -0.20 | -0.20 | -0.25 | 0 | 0 | 9.5 | 8 |
| one-zone, 22000 | h TC +5 C | ON | -0.20 | -0.20 | -0.25 | 0 | 0 | 9.5 | 8 |
| one-zone, 22000 | h TC drop | OFF | -0.05 | -0.05 | -0.05 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | h TC drop | ON | -0.05 | -0.05 | -0.05 | 0 | 0 | 9.1 | 8 |
| one-zone, 22000 | i stopped | OFF | -0.05 | -0.05 | -0.05 | 0 | 1 | 9.1 | 8 |
| one-zone, 22000 | i stopped | ON | -0.05 | -0.05 | -0.05 | 0 | 1 | 9.1 | 8 |
| one-zone, large 44000 | a cone 6 x8 | OFF | -0.02 | -0.01 | -0.04 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | a cone 6 x8 | ON | -0.02 | -0.01 | -0.04 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | b alt 04/6 | OFF | -0.02 | -0.01 | -0.10 | 0 | 0 | 10.3 | 8 |
| one-zone, large 44000 | b alt 04/6 | ON | -0.02 | -0.01 | -0.10 | 0 | 0 | 10.3 | 8 |
| one-zone, large 44000 | c cone 10 | OFF | -0.04 | -0.04 | -0.05 | 0 | 0 | 14.9 | 8 |
| one-zone, large 44000 | c cone 10 | ON | -0.04 | -0.04 | -0.05 | 0 | 0 | 14.9 | 8 |
| one-zone, large 44000 | d no hold | OFF | +0.01 | +0.01 | +0.00 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | d no hold | ON | +0.01 | +0.01 | +0.00 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | e load | OFF | -0.11 | -0.02 | -0.13 | 0 | 0 | 11.4 | 8 |
| one-zone, large 44000 | e load | ON | -0.11 | -0.02 | -0.13 | 0 | 0 | 11.4 | 8 |
| one-zone, large 44000 | f aging | OFF | +1.22 | +1.22 | -0.10 | 0 | 0 | 13.0 | 8 |
| one-zone, large 44000 | f aging | ON | +1.22 | +1.22 | -0.10 | 0 | 0 | 13.0 | 8 |
| one-zone, large 44000 | g K+30% | OFF | -0.05 | -0.03 | -0.05 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | g K+30% | ON | -0.05 | -0.03 | -0.05 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | g K-30% | OFF | -0.11 | -0.10 | -0.11 | 0 | 0 | 10.0 | 8 |
| one-zone, large 44000 | g K-30% | ON | -0.11 | -0.10 | -0.11 | 0 | 0 | 10.0 | 8 |
| one-zone, large 44000 | h TC +5 C | OFF | -0.17 | -0.17 | -0.27 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | h TC +5 C | ON | -0.17 | -0.17 | -0.27 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | h TC drop | OFF | -0.02 | -0.01 | -0.04 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | h TC drop | ON | -0.02 | -0.01 | -0.04 | 0 | 0 | 10.2 | 8 |
| one-zone, large 44000 | i stopped | OFF | -0.02 | -0.01 | -0.04 | 0 | 1 | 10.2 | 8 |
| one-zone, large 44000 | i stopped | ON | -0.02 | -0.01 | -0.04 | 0 | 1 | 10.2 | 8 |
| one-zone, large 44000 | q ladder | OFF | -0.02 | -0.00 | -0.02 | 0 | 0 | 22.7 | 8 |
| one-zone, large 44000 | q ladder | ON | -0.02 | -0.00 | -0.02 | 0 | 0 | 22.7 | 8 |
| one-zone, large 44000 | q ladder K+30% | OFF | -0.04 | -0.03 | -0.04 | 0 | 0 | 22.7 | 8 |
| one-zone, large 44000 | q ladder K+30% | ON | -0.04 | -0.03 | -0.04 | 0 | 0 | 22.7 | 8 |
| one-zone, large 44000 | q ladder + aging | OFF | +1.13 | +1.13 | -0.07 | 0 | 0 | 23.5 | 8 |
| one-zone, large 44000 | q ladder + aging | ON | +1.12 | +1.12 | -0.07 | 0 | 0 | 23.5 | 8 |

### K and gain paths (changes only)


### path

| plant | sequence | zone | K path over the firings (stored K after each firing) | Kp path | firings with a change | last 3 firings change |
|---|---|---|---|---|---|---|
| large 3-zone (x1.5 mass) | q ladder | bot | 2408 > 2408 > 2408 > 2408 > 2320 > 2320 > 2320 > 2320 > 2320 | 0.0274 > 0.0274 > 0.0274 > 0.0274 > 0.0285 > 0.0285 > 0.0285 > 0.0285 > 0.0285 | 1 | +0.0% |
| large 3-zone (x1.5 mass) | q ladder K+30% | bot | 3130 > 3130 > 2897 > 2699 > 2533 > 2392 > 2392 > 2392 > 2392 | 0.0211 > 0.0211 > 0.0228 > 0.0245 > 0.0261 > 0.0276 > 0.0276 > 0.0276 > 0.0276 | 4 | +0.0% |
| large 3-zone (x1.5 mass) | q ladder + aging | bot | 2408 > 2408 > 2408 > 2308 > 2224 > 2224 > 2224 > 2224 > 2224 | 0.0274 > 0.0274 > 0.0274 > 0.0286 > 0.0297 > 0.0297 > 0.0297 > 0.0297 > 0.0297 | 2 | +0.0% |
| large 3-zone (x1.5 mass) | q ladder + aging | top | 2084 > 2084 > 2084 > 2084 > 1995 > 1995 > 1995 > 1995 > 1995 | 0.0317 > 0.0317 > 0.0317 > 0.0317 > 0.0331 > 0.0331 > 0.0331 > 0.0331 > 0.0331 | 1 | +0.0% |
| small 3-zone (fast) | q ladder | bot | 3022 > 3022 > 2924 > 2859 > 2859 > 2770 > 2770 > 2770 > 2770 | 0.0210 > 0.0210 > 0.0217 > 0.0222 > 0.0222 > 0.0229 > 0.0229 > 0.0229 > 0.0229 | 3 | +0.0% |
| small 3-zone (fast) | q ladder K+30% | bot | 3929 > 3929 > 3665 > 3431 > 3230 > 3058 > 2918 > 2918 > 2918 | 0.0161 > 0.0161 > 0.0173 > 0.0185 > 0.0196 > 0.0207 > 0.0217 > 0.0217 > 0.0217 | 5 | -4.6% |
| small 3-zone (fast) | q ladder K+30% | top | 3397 > 3397 > 3397 > 3397 > 3397 > 3397 > 3197 > 3197 > 3197 | 0.0187 > 0.0187 > 0.0187 > 0.0187 > 0.0187 > 0.0187 > 0.0198 > 0.0198 > 0.0198 | 1 | -5.9% |
| small 3-zone (fast) | q ladder K-30% | bot | 2115 > 2115 > 2115 > 2115 > 2179 > 2179 > 2179 > 2179 > 2179 | 0.0300 > 0.0300 > 0.0300 > 0.0300 > 0.0291 > 0.0291 > 0.0291 > 0.0291 > 0.0291 | 1 | +0.0% |
| small 3-zone (fast) | q ladder + aging | bot | 3022 > 3022 > 3022 > 3022 > 2895 > 2783 > 2682 > 2568 > 2463 | 0.0210 > 0.0210 > 0.0210 > 0.0210 > 0.0219 > 0.0228 > 0.0236 > 0.0247 > 0.0257 | 5 | -11.5% |
| small 3-zone (fast) | q ladder + aging | top | 2613 > 2613 > 2613 > 2613 > 2613 > 2613 > 2493 > 2385 > 2285 | 0.0243 > 0.0243 > 0.0243 > 0.0243 > 0.0243 > 0.0243 > 0.0254 > 0.0266 > 0.0277 | 3 | -12.5% |
| one-zone, large 44000 | q ladder + aging | zone | 2338 > 2338 > 2338 > 2338 > 2134 > 1959 > 1804 > 1804 > 1804 | 0.0303 > 0.0303 > 0.0303 > 0.0303 > 0.0332 > 0.0361 > 0.0393 > 0.0393 > 0.0393 | 3 | -7.9% |

### Weak-element warning and measure-only fit


### weak

| plant | sequence | arm | first firing the stored-K warning (ratio < 0.7) shows | first firing a measure-only warning (fit K / baseline < 0.7, 4+ observations) would show | final stored K / baseline | smallest fit / baseline |
|---|---|---|---|---|---|---|
| ownerkiln3 (3 zones) | a cone 6 x8 | ON | - / - / - | - / 4 / - | 1.00 / 1.00 / 1.00 | 1.14 / 0.60 / 1.24 |
| ownerkiln3 (3 zones) | b alt 04/6 | ON | - / - / - | - / 6 / - | 1.00 / 1.00 / 1.00 | 1.10 / 0.61 / 1.20 |
| ownerkiln3 (3 zones) | d no hold | ON | - / - / - | - / 7 / - | 1.00 / 1.00 / 1.00 | 1.12 / 0.58 / 1.23 |
| ownerkiln3 (3 zones) | e load | ON | - / - / - | - / 4 / - | 1.00 / 1.00 / 1.00 | 1.14 / 0.54 / 1.24 |
| ownerkiln3 (3 zones) | f aging | ON | - / - / - | - / 4 / - | 1.00 / 1.00 / 1.00 | 1.12 / 0.36 / 1.22 |
| ownerkiln3 (3 zones) | g K+30% | ON | - / - / - | - / 4 / - | 1.00 / 1.00 / 1.00 | 0.87 / 0.46 / 0.95 |
| ownerkiln3 (3 zones) | g K-30% | ON | - / - / - | - / 4 / - | 1.00 / 1.00 / 1.00 | 1.66 / 0.65 / 1.82 |
| ownerkiln3 (3 zones) | h TC +5 C | ON | - / - / - | - / 4 / - | 1.00 / 1.00 / 1.00 | 1.17 / 0.58 / 1.19 |
| ownerkiln3 (3 zones) | h TC drop | ON | - / - / - | - / 4 / - | 1.00 / 1.00 / 1.00 | 1.14 / 0.60 / 1.24 |
| ownerkiln3 (3 zones) | i stopped | ON | - / - / - | - / 5 / - | 1.00 / 1.00 / 1.00 | 1.14 / 0.60 / 1.24 |
| large 3-zone (x1.5 mass) | a cone 6 x8 | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| large 3-zone (x1.5 mass) | b alt 04/6 | ON | - / - / - | 7 / 7 / 7 | 1.00 / 1.00 / 1.00 | 0.14 / 0.17 / 0.18 |
| large 3-zone (x1.5 mass) | c cone 10 | ON | - / - / - | 4 / 4 / 4 | 1.00 / 1.00 / 1.00 | 0.19 / 0.23 / 0.23 |
| large 3-zone (x1.5 mass) | d no hold | ON | - / - / - | 7 / 7 / 7 | 1.00 / 1.00 / 1.00 | 0.14 / 0.17 / 0.18 |
| large 3-zone (x1.5 mass) | e load | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| large 3-zone (x1.5 mass) | f aging | ON | - / - / - | - / - / - | 1.00 / 1.00 / 1.00 | - / - / - |
| large 3-zone (x1.5 mass) | g K+30% | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| large 3-zone (x1.5 mass) | g K-30% | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| large 3-zone (x1.5 mass) | h TC +5 C | ON | - / - / - | 7 / 7 / 7 | 1.00 / 1.00 / 1.00 | 0.14 / 0.15 / 0.16 |
| large 3-zone (x1.5 mass) | h TC drop | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| large 3-zone (x1.5 mass) | i stopped | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| large 3-zone (x1.5 mass) | q ladder | ON | none | none | 0.96 / 1.00 / 1.00 | 0.71 / 0.89 / 0.77 |
| large 3-zone (x1.5 mass) | q ladder K+30% | ON | - / - / - | 2 / 7 / 4 | 0.76 / 1.00 / 1.00 | 0.50 / 0.66 / 0.58 |
| large 3-zone (x1.5 mass) | q ladder K-30% | ON | none | none | 1.00 / 1.00 / 1.00 | 1.03 / - / - |
| large 3-zone (x1.5 mass) | q ladder + aging | ON | - / - / - | 7 / - / 5 | 0.92 / 1.00 / 0.96 | 0.59 / 0.74 / 0.62 |
| small 3-zone (fast) | a cone 6 x8 | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| small 3-zone (fast) | b alt 04/6 | ON | - / - / - | 7 / 7 / 7 | 1.00 / 1.00 / 1.00 | 0.10 / 0.14 / 0.15 |
| small 3-zone (fast) | c cone 10 | ON | - / - / - | 4 / 4 / 4 | 1.00 / 1.00 / 1.00 | 0.15 / 0.19 / 0.18 |
| small 3-zone (fast) | d no hold | ON | - / - / - | 7 / 7 / 7 | 1.00 / 1.00 / 1.00 | 0.10 / 0.14 / 0.15 |
| small 3-zone (fast) | e load | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| small 3-zone (fast) | f aging | ON | - / - / - | - / - / - | 1.00 / 1.00 / 1.00 | - / - / - |
| small 3-zone (fast) | g K+30% | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| small 3-zone (fast) | g K-30% | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| small 3-zone (fast) | h TC +5 C | ON | - / - / - | 7 / 7 / 7 | 1.00 / 1.00 / 1.00 | 0.10 / 0.15 / 0.15 |
| small 3-zone (fast) | h TC drop | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| small 3-zone (fast) | i stopped | ON | none | none | 1.00 / 1.00 / 1.00 | - / - / - |
| small 3-zone (fast) | q ladder | ON | none | none | 0.92 / 1.00 / 1.00 | 0.71 / - / 0.74 |
| small 3-zone (fast) | q ladder K+30% | ON | - / - / - | 2 / 4 / 4 | 0.74 / 1.00 / 0.94 | 0.53 / 0.50 / 0.61 |
| small 3-zone (fast) | q ladder K-30% | ON | none | none | 1.03 / 1.00 / 1.00 | 1.20 / - / - |
| small 3-zone (fast) | q ladder + aging | ON | - / - / - | 6 / 7 / 6 | 0.81 / 1.00 / 0.88 | 0.62 / 0.68 / 0.66 |
| one-zone, 22000 | a cone 6 x8 | ON | none | none | 1.00 | - |
| one-zone, 22000 | b alt 04/6 | ON | - | 7 | 1.00 | 0.16 |
| one-zone, 22000 | c cone 10 | ON | - | 4 | 1.00 | 0.22 |
| one-zone, 22000 | d no hold | ON | - | 7 | 1.00 | 0.16 |
| one-zone, 22000 | e load | ON | none | none | 1.00 | - |
| one-zone, 22000 | f aging | ON | - | - | 1.00 | - |
| one-zone, 22000 | g K+30% | ON | none | none | 1.00 | - |
| one-zone, 22000 | g K-30% | ON | none | none | 1.00 | - |
| one-zone, 22000 | h TC +5 C | ON | - | 7 | 1.00 | 0.15 |
| one-zone, 22000 | h TC drop | ON | none | none | 1.00 | - |
| one-zone, 22000 | i stopped | ON | none | none | 1.00 | - |
| one-zone, large 44000 | a cone 6 x8 | ON | none | none | 1.00 | - |
| one-zone, large 44000 | b alt 04/6 | ON | - | 7 | 1.00 | 0.09 |
| one-zone, large 44000 | c cone 10 | ON | - | 4 | 1.00 | 0.13 |
| one-zone, large 44000 | d no hold | ON | - | 7 | 1.00 | 0.09 |
| one-zone, large 44000 | e load | ON | none | none | 1.00 | - |
| one-zone, large 44000 | f aging | ON | - | - | 1.00 | - |
| one-zone, large 44000 | g K+30% | ON | none | none | 1.00 | - |
| one-zone, large 44000 | g K-30% | ON | none | none | 1.00 | - |
| one-zone, large 44000 | h TC +5 C | ON | - | 7 | 1.00 | 0.09 |
| one-zone, large 44000 | h TC drop | ON | none | none | 1.00 | - |
| one-zone, large 44000 | i stopped | ON | none | none | 1.00 | - |
| one-zone, large 44000 | q ladder | ON | - | 4 | 1.00 | 0.45 |
| one-zone, large 44000 | q ladder K+30% | ON | - | 4 | 1.00 | 0.33 |
| one-zone, large 44000 | q ladder + aging | ON | - | 4 | 0.77 | 0.37 |

### Why nothing was written (ownerkiln3 gm etc.)


### why

| plant (ON arms, all sequences, all zone-firings) | stretched | fewobs | clustered | implausible | stopped | gathering | applied/none |
|---|---|---|---|---|---|---|---|
| ownerkiln3 (3 zones) | 228 | 0 | 0 | 0 | 9 | 3 | 0 |
| large 3-zone (x1.5 mass) | 303 | 28 | 18 | 0 | 3 | 0 | 8 |
| small 3-zone (fast) | 102 | 202 | 22 | 13 | 3 | 0 | 18 |
| one-zone, 22000 | 2 | 74 | 5 | 6 | 1 | 0 | 0 |
| one-zone, large 44000 | 81 | 12 | 10 | 5 | 1 | 0 | 3 |

## Findings

1. Drift: none. K stops changing after 4 to 6 firings (qp small3: 3929, 3665, 3431, 3230, 3058, 2918, then
   flat; true K about 3022, so 3% overshoot). Each step is at most about 6 to 8%, as the 0.15 blend and 20% cap predict.
   The only continuing walk is in aging (qf), where K tracks the real decline.
2. Worse by more than 0.1 cone: none. Smaller differences: qp ON +0.09/+0.13/+0.11 against OFF
   +0.03/+0.06/+0.04 (small3), because K walked past the real value and Kp rose to 0.0217. qm small3 ON +0.14/+0.18/+0.07
   against OFF +0.11/+0.15/+0.04.
3. Cases where learning could have helped and did nothing (ON equals OFF): small3 gm over-fire +0.52 to +0.62
   (worst +0.83); small3 h1 (+5 C) +0.41 to +0.75; small3 f +0.79; oz44 f +1.22 over; ownerkiln3 gm two guard faults,
   unfinished at -2.9 cone; ownerkiln3 f unfinished at -5.2 cone. These rows are pre-existing plant/start-value
   behaviour, identical in both arms.
4. Coupling writes: zero in every run (coupled solve needs N+2 joint rows).
5. Weak warning. The stored-K ratio never went below 0.7 in any ON run: +30% start settles at 0.74, ladder
   aging reaches 0.77 to 1.00 (oz44 0.77, small3 0.81 to 0.88) by firing 8, because the blend lags the 30% decline.
   It has no false positive in any sequence. It can only fire after the adjusting has lowered the stored K, so it
   needs the adjusting. A baseline K more than 43% too high would trip it on a healthy kiln.
   Measure-only (raw fit over baseline, no gating) would show below 0.7 at firings 6 to 7 (small3), 5 to 7 (large3), 4 (oz44)
   under aging, but also falsely in b, c, d, h1 where a 90 or 120 C soak gives 0.09 to 0.23, and in the ownerkiln3 middle zone
   (0.36 to 0.65 in every sequence). It would need the temperature carry, plausibility and blend gates, which are part of the adjusting code.
   The warning has no UI reader, only the JSON of `GET /api/adaptive_tune`.

## What reads the learner output (cost of removal)

- Executor: `profile_executor.c` 948-950 (fuzzy harvest freeze), 1042 (zone tick), 1902 (run end);
  `profile_executor_status.c` 202 (halt, clean=false); `profile_executor_pid_tick.c` 611, 628 (fuzzy confidence).
- Autotune opt-in and baseline: `autotune_engine_allzones_accept.c` 105; `autotune_engine_guard.c` 717, 804, 815-816;
  `autotune_az_accept.c` 52, 61.
- Feasibility: `profile_feasibility.c` 193-205 reads model source EFFECTIVE, which the learner sets.
- HTTP: `adaptive_tune_http.c/.h` (82-111 status JSON, 210, 275), `route_tier_table.h` 346-351, `main_network_http.c` 621-631.
- Config and UI: `zones_config_accessors.c` 297-326 and 3586 (enabled field, persisted), `zones_http_post_parse.c` 509-529,
  `zones_page.html` about 5281-5440 (enable and revert).
- Backup: `backup_export.c` 714-779, `backup_import.c` 344-353, 2774-2780, 3743-3746.
- PC tools: `tools/PcTools/src/kilnctrl/adaptive_tune_http_client.py`, `bench_test/cases_web_prof.py` 930-939, `cfg_convert.py`, `config_convert.py`.
- Docs: `ELEMENT_AGING_PLAN.md`, `AUTOTUNE_ALL_ZONES.md`, `ADAPTIVE_FUZZY_EVALUATION.md`.
- Removing only the adjusting (the K blend and gain rescale writer) leaves all of these in place; removing the learner
  entirely touches the persisted enabled field (backup compatibility) and the fuzzy freeze.

## Limits

- PID mode only; the fuzzy freeze in dwell and the confidence floor are not simulated.
- Start values are stored results, not fresh autotunes. "Large/small" are mass variants, not geometry.
- ownerkiln3 cannot reach cone 10, so sequence c skips it.
- Deterministic sim; one seed per firing index, same in both arms. Aging is a uniform power and CT decline.
- The learner ring is RAM only per boot; the sim keeps it across firings, which favours the learner.
- Eight firings only: a slow weak-element decline over many more firings is not covered.

## Recommendation

Change a named rule, narrowly: the learner as built almost never reaches its apply step, because a firing
rarely harvests four settled dwells with spread duties and most firings are excluded by the 10% stretch rule. It
is harmless (no firing worse by 0.1 cone, no drift, no false warning) and in its best case gives no better
cone error. So there is no evidence to justify its adjusting, nor to justify the cost of removal now.
Proposed: (1) keep as is for firing quality, do not extend it; (2) change the weak-element warning rule so
it does not depend on the adjusting: compare a gated measurement (same plausibility and temperature-carry gates) against
the baseline, which the study shows cannot be done with the raw fit; (3) if a simpler product is wanted, the fallback is
"keep measuring and the warning, remove the adjusting", at the cost of the reader list above. The adjusting did no good in any row, so
owner may choose the fallback without losing cone accuracy.
