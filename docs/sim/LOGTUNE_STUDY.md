# LOGTUNE: what the all-zones autotune would have given from the real run of 2026-12-26

Offline study, 2026-12-26. No kiln access. Nothing entered, no shipped code changed. Data and scripts: `docs/sim/data/logtune/`.

## Answer in plain words

1. **The run was nearly stationary, so the log gives usable numbers.** From 10:00 to 11:50 UTC the three zones held 0.78 / 0.34 / 0.83 delivered duty (top / middle / bottom). Gains and a model built on that are in the table below. They are close to what the host sim's own complete autotune gives on the `nom` plant (Kp 0.018 / 0.007 / 0.020, Ti 4000 / 14700 / 3900 s), except the middle zone, where the log says K 2700 and tau 29 ks against the sim's 4060 and 49 ks.
2. **The shipped dwell rule would not reliably have accepted even on the clean stretch** with my reconstruction of the delivered series: the bottom zone's fit slides to a long-tau extrapolation (u 0.87 to 0.90 against a window mean of 0.83) in most variants. The whole-history fit reproduces the engine's own failure (middle u 0.11 to 0.12, engine 0.119).
3. **Today's stored gains (Kp 0.0371, Ki 0.0001, Kd 0.7476, no model) are 2 times the proposed Kp, 20 to 100 times the proposed Ki, with a Kd the proposed set does not use.** In the host sim today's gains trip guard 4 in the cone 6 firing on the nominal plant (11.2 h, -1.5 cone); the log set fires cone 04 and cone 6 without a trip on `nom` (cone 6 top -0.54, middle +0.28, bottom +0.04; target 0.35).
4. **The duty mismatch is the window code.** The heater takes its duty once per 60 s window, at the window boundary, and never re-reads it inside the window (`heater_output.c`, `heater_output_duty_ex`). The poll's `duty` is the live PID value, not the baked one. With the top thermocouple moving with its heater, the boundary tick sees a different reading from the time average. Measured, clean stretch: commanded mean 0.747, relay on-fraction 0.784, current 0.794.
5. **Would I trust it for a first firing?** Not on its own. It is a sound starting point for top and bottom (spread 5 to 8 percent) and a weaker one for the middle zone (K spread 10 percent, a drifting duty). A first firing would need a cone 04 run with the guards on and a watcher. The sim says cone 6 on a nominal kiln is within target for two of three zones.

## Measured and simulated

| item | kind |
| --- | --- |
| relay states, commanded duty, readings, currents, checkpoint, ramp 1, cold start | **measured** (poll log, 10.5 s) |
| fits of u_inf, tau, k', two-point loss model, tangent L | **real C** (`autotune_allzones_ident.c` as a DLL) on **measured** series |
| delivered duty series used in the fits | **reconstructed** (relay on-state, trailing mean of 6, 30 or 60 samples); the engine used 1 Hz on-ticks, not logged |
| SIMC gains, feed-forward values | the engine's formulas (`az_res_simc_calc`, `az_res_model`) re-evaluated in Python on the fitted values |
| firings, complete autotune | **simulated** (host sim, `sim_realexec`, `ownerkiln_rows.py` at, nominal / low / high / as-run plants) |

Could not be reproduced exactly: the engine's 10 s on-tick series (so which windows it would have accepted), the ambient it used (I took 23.8 C, the mean of the three first readings; 1 C moves K by 0.1 percent), the dwell store start (08:24 assumed), the exact k' window (ramp 1's last 10 min before 03:03:17).

## Proposed values (log order: top, middle, bottom; base = clean stretch 10:00 to 11:50)

K and gains use T_test 948.5, T_amb 23.8, checkpoint T_cp 717.2. Range = across the windows (10:00 to 11:50, 10:00 to 11:24, 09:52 to 11:50, 08:24 to 10:41, the clean parts of 08:24 to 10:41), proxy smoothing 6 / 30 / 60, ambient 22.8 to 24.8, relay-state versus current as duty, and a bottom-zone fit extrapolated to u 0.90.

| quantity | top | middle | bottom |
| --- | --- | --- | --- |
| hold duty u (delivered) | 0.782 (0.775 to 0.812) | 0.339 (0.332 to 0.369) | 0.832 (0.827 to 0.904) |
| K, C per duty | 1183 (1138 to 1193) | 2725 (2504 to 2785) | 1112 (1023 to 1118) |
| w | 1.20 (1.17 to 1.22) | 0.52 (0.50 to 0.55) | 1.28 (1.25 to 1.34) |
| k', C/s per duty (checkpoint) | 0.087 (0.083 to 0.092) | 0.095 (0.089 to 0.103) | 0.097 (0.089 to 0.097) |
| tau = K / k', s | 13570 (12310 to 14360) | 28810 (24430 to 30570) | 11480 (10530 to 12290) |
| dead time, tangent L (cold) | 575 to 600 s | 651 to 660 s | 623 to 638 s |
| L' used (0.25 x L, floor 90) | 150 | 164 | 158 |
| stored feed-forward dead time (L' + 60 s window) | 210 | 224 | 218 |
| loss curve alpha (two-point) | 7.0e-4 (6.0 to 7.3e-4) | 2.5e-4 (2.0 to 2.7e-4) | 8.9e-4 (7.4 to 9.0e-4) |
| loss curve beta | 6.1e-14 (5.4e-14 to 1.1e-13) | 5.0e-14 (4.1e-14 to 8.5e-14) | 4.5e-15 (2.6e-17 to 9.8e-14) |
| Kp | 0.0188 (0.0186 to 0.0195) | 0.0092 (0.0090 to 0.0100) | 0.0189 (0.0188 to 0.0202) |
| Ti, s | 4070 (3690 to 4310) | 8640 (7330 to 9170) | 3440 (3160 to 3690) |
| Ki = Kp / Ti | 4.6e-6 (4.4 to 5.2e-6) | 1.07e-6 (0.99 to 1.34e-6) | 5.5e-6 (5.3 to 6.3e-6) |
| Kd | 0 | 0 | 0 |
| loop gain Kp x K (limit 2.6) | 22 | 25 | 21 |
| Kp x span (limit 40, clamp 60) | 21 | 10 | 21 |

Shape: no relay result (the run's dwell-only form: the dwell fit gives K, w and the two-point loss curve; k' comes from the checkpoint ramp window because the dwell-entry k' was 0; dead time from the cold tangent, scaled 0.25). The loss curve is the exact two-point curve (`aaz_loss_two_point`) through the checkpoint hold (717.2 C) and the dwell hold (948.5 C). Checkpoint holds fitted: u_cp 0.54 / 0.22 / 0.62, tau 735 to 900 s.

## Q1 method and findings

- Series: `series.csv` from `poll.jsonl` (5012 rows). Delivered duty proxy as above. Fit code: real `aaz_exp_fit`, `aaz_stationary`, `aaz_exp_fit_converged_with`, `aaz_kprime`, `aaz_tangent_l`, `aaz_loss_two_point`, rules of `az_ws_dwell_fit_one` and the 3 percent midpoint rule.
- Windows (`results/q1_dwell_fits.txt`): the whole dwell fits the middle at u 0.106 to 0.122 (the engine stored 0.119) and the top at 0.80 to 0.92 (engine 0.96): the engine's failure is reproduced by the long-tail extrapolation, not by a different input. 08:24 to 10:41 and 08:24 to 11:24 are not accepted by either route (the disturbance 09:34 to 09:52 and a drifting middle zone), the last-60-min second chance passes for one zone at most. Clean windows (10:00 to 11:50, 10:00 to 11:24, 09:52 to 11:50): u 0.786 to 0.790 top, 0.332 to 0.337 middle, bottom 0.83 or an extrapolated 0.87 to 0.90; whether all three zones pass at once depends on the proxy smoothing (only 10:00 to 11:24 with smoothing 60 gets two of three).
- Spread over windows is small for top and middle (under 2 percent in u), the bottom's is the fit's extrapolation (9 percent).
- Measured block means: top 0.79 to 0.80 until 09:24, disturbed 09:24 and from 11:54 (0.83, 0.86); middle drifts 0.35, 0.38, 0.36, 0.36, 0.32, 0.35, 0.33, 0.30; bottom 0.83 to 0.85 (`results/q2_block_means_dwell.txt`).
- The ramp 1 window at 02:53 to 03:03: bottom zone saturated (duty 1.0), its k' therefore has a lower bound character (range 0.089 to 0.097).

## Q2 how sure

Delivered versus commanded (`results/q2_delivered_vs_commanded.txt`), top zone:

| stretch | commanded mean | relay on-fraction | current / on-current |
| --- | --- | --- | --- |
| clean 10:00 to 11:50 | 0.747 | 0.784 | 0.794 |
| disturbance 09:34 to 09:52 | 0.688 | 0.824 | 0.825 |
| late 11:57 to 12:26 | 0.649 | 0.878 | 0.875 |

Middle: 0.320 / 0.342 / 0.347. Bottom: 0.839 / 0.832 / 0.839.

**Cause (code and data).**
1. `heater_output_duty_ex` bakes `on_ms = duty x window` once at the window start. No re-evaluation inside the window, and `profile_executor_pid_tick.c` passes the duty on every tick but it is only read at the boundary. The poll's `duty` is the live PID output, so its mean is not the delivered duty.
2. The boundary tick comes right after the off tail of the window. With the top reading moving with its own heater (raw reading 1.5 C lower with the relay open in the clean stretch, 5 to 8 C lower in the disturbed stretches), the PID sees a lower reading and a higher duty at the boundary: the P term is Kp 0.0187 per C. Measured: commanded duty with the relay open 0.805, closed 0.731, last sample before the rising edge 0.814, mean 0.747. Delivered 0.784 sits between the mean and the boundary value, as expected.
3. In the late stretch the pattern is runs of three windows, 160 s on and 20 s off (`results/q2_run_lengths.txt`): about two of three windows were baked at a duty of 1.0. The sampled duty never shows that value (4 of 164 samples above 0.95), so the polls cannot show what the boundary tick saw. The status thermocouple readings dip 10 to 40 C below the median in 9 of 164 samples, 8 of them with the relay open (`results/q2_reading_offsets.txt`); a dip of that size at a boundary gives duty 1.0. That is a candidate, **not proven**; a 1 Hz trace of the boundary tick would settle it.

**Bias on the numbers.** The engine fits the on-tick fraction, so K, w and the loss curve are in delivered duty and are right as delivered. The run-time loop and feed-forward command a duty and deliver more than that on the top zone: about +5 percent (clean), up to +35 percent in the disturbed stretches. K of the top zone is therefore about 3 to 5 percent too low in commanded terms (K on the commanded duty 1.1 to 1.2 k against 1.18 k), and its Ki, which the PI uses to absorb the offset, matters more than the model. The disturbed stretches pull the top's hold duty up (0.83 to 0.86 against 0.79) and the middle's down (0.30 against 0.35): coupling of the middle on the top is -0.3 per unit duty on the relay on-fractions (standard error 0.12) and -0.06 (0.16) on the current, not significant either way, so I use none; the range is -0.4 to 0.

Likely ranges: top K +-4 percent, middle K +-5 percent (drift 0.35 to 0.30 not settled; the true asymptote may be lower, K larger), bottom K -8 to +0.5 percent (extrapolation).

## Q3 firings (simulated)

Plants `nom`, `high`, `asrun` (low: a complete autotune refuses, as the real run did; firings with (a) and (b) on low: see the m1 file). Profiles h10 cone 04, 6, 10, current sensors on, two seeds; top thermocouple disturbance `KILN_TCNOISE_LEVEL` 8 C falling to 1.5 C and constant 5 C (the two-level model of the TCNOISE study). Cone error is bottom / middle / top; the target is +-0.35. "(c) complete autotune" is the same plant's own autotune at the default level (948.5 C). Full table: `results/fire_m2_nom_high_asrun.json` (the other seed is within 0.05 cone except where noted).

| plant, cone | (a) today's gains | (b) log set | (c) complete autotune |
| --- | --- | --- | --- |
| nom 04, clean | +0.06 / +0.24 / -0.14, 10.8 h | +0.13 / +0.21 / -0.11, 11.5 h | +0.18 / +0.11 / -0.08, 12.1 h |
| nom 6, clean | **trip guard 4**, 11.2 h, -1.5 / -1.1 / -2.1 | +0.04 / +0.28 / **-0.54**, 13.5 h | -0.10 / -0.02 / **-0.91**, 16.2 h |
| nom 6, top noise falling | trip, -0.9 / -0.5 / -1.6 | +0.02 / +0.27 / -0.66 | +0.22 / +0.26 / -0.56 |
| nom 6, top noise const 5 | -0.30 / +0.20 / -1.17 | -0.03 / +0.25 / -0.87 | +0.04 / -0.06 / -0.80 |
| nom 10, clean | trip, -8.4 / -8.0 / -9.2 | **trip**, -3.1 / -2.8 / -3.8, 21 h | trip, -7.4 / -7.4 / -8.4 |
| nom 10, top noise falling | -0.27 / +0.21 / -1.41, 29 h | trip, -1.3 / -1.1 / -2.2 | +0.18 / +0.35 / -1.08 |
| high 04, clean | -0.02 / +0.22 / -0.47 | -0.04 / +0.06 / -0.41 | +0.22 / +0.14 / -0.11 |
| high 6, 10 | trips, -5 to -10 cones (cannot reach) | trips or -5 to -8 | -5 to -8 |
| asrun 04 | -4.7 / -4.6 / -6.1 | -5.0 / -4.9 / -6.4 | -6.1 / -6.2 / -7.4 |
| asrun 6, 10 | -19 to -35 | -20 to -36 | -22 to -38 |

Reading: on `nom` the log set is as good as today's gains and the complete autotune at cone 04, better than today's at cone 6 (no trip), and has the same top-zone cone 6 undershoot (-0.5 to -0.9) the complete autotune shows. The top thermocouple disturbance moves the cone error by 0.1 to 0.2 for the log set. At cone 10 nothing reaches the target on `nom` (the plant does not get there, firings run 20 to 30 h); `high` and `as-run` cannot reach cone 6 or 10 with any set (baseline, not control). Guard trips: all trips are guard 4 drift, in today's set at cone 6 and 10 and in the log set at cone 10 (nom), 6 (high); none of the guards 1 to 3. The log set without the model (gains only) is slower (18 h at cone 04) but lands within 0.2 on cone 04 and 6; the model matters for time, not error.
Not done: the one-zone variant, cone 6 on `low` with (b), more seeds, and **the refitted plant (OKREFIT) was not used**: every row must be repeated there, with the log's own plant, before any trust is placed in them. Also the sim's cold response is faster than the real kiln's (3 x), and the sim plant ambient is 8.5 C against 23.8 C in the log set's fit context.

## Q4 can they be entered

Nothing was entered. The fields:
- Web zones page POST keys per zone `z<i>_kp`, `_ki`, `_kd`, `_k`, `_tau`, `_deadtime` (K at most 5000, times at most 86400 s; all proposed values fit). The loss curve, the fit context (`model_fit_temp_c`, `model_fit_ambient_c`) and the model source have no page key and are carried over unchanged by a page save (`zones_http_post_parse.c`).
- Backup file, per zone tuning entry: `pid_kp`, `pid_ki`, `pid_kd`, `model_k_dc`, `model_tau_s`, `model_dead_time_s` (all three together), `model_fit_temp_c` with `model_fit_ambient_c` (together), `loss_source`, `loss_alpha`, `loss_beta`, `loss_t_amb_c`, `loss_t_lo_c`, `loss_t_hi_c` (all together; the fit temperature must lie in [ambient + 5, loss_t_hi_c]), `model_source` (`backup_import.c`).
- A single-zone page entry cannot set the loss curve; only the backup file, or an accepted autotune, sets the full set.
- Checks that refuse a start: `profile_executor_run.c` ("no firing without PID constants", owner 2026-12-16) refuses only a zone whose gains are all zero; **no check refuses a start for lack of an accepted autotune**. Today's stored gains satisfy it. A run with entered gains and no model has no feed-forward.
- Entered values should be written as: Kd 0, Ki as the table, dead time the stored feed-forward value (L' + 60 s).

## Limits

- The reconstructed delivered series is noisy (a 0/1 sample every 10.5 s); fit taus of 20 to 1000 s are noise-driven in some windows, u_inf by its mean is the stable quantity.
- k' is from the checkpoint window with the bottom zone saturated; ambient 23.8 C is assumed.
- Firing rows use the sim's plant, not the real kiln; zone order there is bottom, middle, top.
- The Q2 cause is code-established for the baking and measured for the clean stretch, unproven for the disturbed one.
