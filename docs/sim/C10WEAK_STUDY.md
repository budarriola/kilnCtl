# c10weak: the slow-plant cone 10 under-fires (real-executor matrix, 2026-12-23)

Measurement study. No firmware behaviour changed. Dev tip 21f9791be, real-executor harness (`firmware/KilnFW/App/test/sim_realexec.c`, docs/sim/REALEXEC_HARNESS.md), 6 plants x 8 profiles = 48 rows, `RX_MAX_RAMP=1000`, plant files `docs/sim/data/g1slow_plants`, scored in the CONE_TAIL frame (heat work to peak - 150 C against the plan through the programmed cool). Zone order bottom / middle (J7) / top. The matrix runner is `docs/sim/data/c10weak_matrix.sh` (parallel form of g1slow_matrix.sh; edit the paths). Prototype remedies need the patch `docs/sim/data/c10weak_proto.patch.txt` (see "What was prototyped"); nothing in this study is in the firmware.

## 1. Fresh baseline (dev tip, before any change)

Self-check pins unchanged: brtf6slow ends at 10.043 h, cone -0.40 / -0.47 / -0.37, no trip. Full rows: `docs/sim/data/c10weak_baseline.csv`.

- Outside +/-0.35: 4 of 48, not 5. All four are slow-plant C10COOL (top zone, tail frame): slow x1 C10COOL60 -0.55 and C10COOL150 -0.62, slow x1.5 C10COOL60 -0.53 and C10COOL150 -0.62. In each the other two zones end at +0.20 .. +0.23.
- The fifth row of the task, slow x1.5 C10RPL, is no longer outside: it ends at +0.21 / +0.21 / -0.23 (hold end 35.326 h). Its 34.31 h guard 1 fault is gone (g1ct), so the old "-0.51 with a fault" row is now an in-band under-fire of -0.23. Slow x1 C10RPL (docs: guard 1 at 33.27 h) ends +0.21 / +0.21 / -0.23 at hold end 33.335 h, no fault.
- Faulted rows: 0 of 48. No run fault, no Pico trip in any row. No WT-COOL-G12 guard 1 fault remains in the matrix (the slow C10COOL60 / C10COOL150 rows, which faulted at 18.61 h / 19.36 h / 19.71 h in the endrule3 table, finish at 19.35 / 18.96 / 21.00 / 20.47 h).
- Worst over-fire in the matrix is +0.33 (slow x1.5 C6DHSC middle, C6IRED middle), worst under-fire -0.62. Other rows near the band: slow x1.5 C6IRED -0.31 / +0.33 spread, slow x1.5 FSCG1 -0.32 / +0.31, slow x1.5 QICA -0.31.
- Rows reported as "capped" in the data (C10RPL, QICA) reached the end of the plan's hold and were still cooling at the harness's 40 h limit; they did not fault. The hours column everywhere in this study is the hold end.

## 2. Where the weak top's missing heat work comes from

Four COOL rows and the C10RPL row, from `RX_PHASE=1` and `RX_TRACE` (`docs/sim/data/c10weak_decomposition.txt`, `decomp.py` computes the true sensor node heat work of each zone along the trace; the shares are the share of the bottom-minus-top heat work difference by period).

| row | ramp lock | released by | E / S at the end | lead tail score | top at the end vs leads | top deficit by period |
|---|---|---|---|---|---|---|
| slow x1 C10COOL60 | 16.55 to 19.35 h (2.80 h) | lead cap (reason 2) | E +0.306, S +0.647 | +0.20 / +0.21 | 1256.8 C against 1267.4 / 1263.7 (10.6 C behind) | 8% before the lock, 89% in the lock, 3% in the first hour of the cool |
| slow x1 C10COOL150 | 16.55 to 18.96 h (2.41 h) | lead cap | E +0.303, S +0.636 | +0.20 / +0.21 | 10.7 C behind | 10% / 88% / 2% |
| slow x1.5 C10COOL60 | 15.84 to 21.00 h (5.15 h) | lead cap | E +0.301, S +0.616 | +0.23 / +0.23 | 10.4 C behind | 0% / 97% / 3% |
| slow x1.5 C10COOL150 | 15.84 to 20.47 h (4.63 h) | lead cap | E +0.300, S +0.624 | +0.22 / +0.22 | 10.5 C behind | 0% / 97% / 3% |
| slow x1.5 C10RPL | 28.06 to 34.83 h (6.77 h) | equal miss (reason 1) | E +0.236, S +0.235 | +0.21 / +0.21 | 11.3 C behind | 1% / 87% / 12% |

What the rows show, all five alike:

1. The leads reach the peak with the top about 10.5 C behind them. Top, in the trace at full duty, rises only 6 to 9 C per hour near 1250 C (C10RPL 2.4 C/h), so it falls 28 C behind the stretched shared setpoint (DIAG: max lag 28 C top, 20 to 24 C leads). The kiln is power-limited there for the top, not slow to start: the top runs at duty 1.00 for 100% of the ramp lock in every row (it is at 0.95 or more from about 850 C onward).
2. The ramp lock holds the schedule for the top and the lead back-off (`WZR_LEAD_BACKOFF_C`, 10 C) holds the leads at the top's reading plus 10 C (trace: the back-off offset on the leads is -18 C against the shared setpoint, which is the 28 C lag less 10 C). The leads therefore run a constant 10 C above the top for the 2.4 to 6.8 h of the lock. At 1250 to 1270 C one cone is about 15 C of constant temperature (ln k changes 0.042 per C, 0.634 per cone), so the whole bottom-minus-top heat work difference of 0.56 to 0.64 cone (F ratio to the floor of the cool) is that 10 C held for hours: 87 to 97% of it accrues inside the lock, not in the ramp before it and not in the cool after the end (2 to 3% in the first hour of the cool, 12% for C10RPL where the 30 minute 1280 C hold follows).
3. The end rule does what the owner decided: the leads are capped at E = +0.30 (forecast), and the end fires with the leads at +0.20 / +0.23 actual (the forecast runs about 0.1 above the result, ENDRULE-DH LOW-2). It can never reach the equal-miss split because the laggard's forecast shortfall S is 0.62 to 0.65, twice the cap, and S stays that large because of the 10 C the leads were allowed to keep. The cap, not the stretch limit, binds (hold-back total 8670 to 18466 s against a stretch budget of 68800 to 79100 s, the planned lower bound at 100%).
4. At the end of the heating the top is at -0.76 .. -0.95 against the plan to the end of the cool (the tail plan, PHASE vs_tailplan), the leads at -0.07 .. +0.12; the cool then adds 0.14 to 0.40 to the top and 0.10 to 0.27 to the leads (both follow the falling setpoint late): the final -0.53 .. -0.62 and +0.20 .. +0.23.
5. Top's duty through the first hour of the cool: 0.86 (COOL60 x1), 0.59 (COOL150 x1), 0.81 (COOL60 x1.5), 0.45 (COOL150 x1.5). At 60 C/h the top keeps near full power for the first ten minutes because it sits below the falling setpoint, then follows; at 150 C/h the setpoint falls past it within minutes. So a weak top is at full power the whole hold-back and about the first 10 to 20 minutes of the cool, and not after.

Which single limit moves each row most (measured, section 3, top zone tail score): the lead back-off size, not the lead cap and not the stretch limit. From 10 C to 5 C the four COOL tops move -0.55 / -0.62 / -0.53 / -0.62 to -0.23 / -0.29 / -0.21 / -0.26 (+0.32 to +0.33 each); lifting the lead cap from 0.30 to 0.60 moves them to -0.37 / -0.46 / -0.37 / -0.45 (+0.16 to +0.18); the stretch limit at 150 / 200 / 300% moves nothing. C10RPL: -0.23 -> -0.12 (back-off 5 C), -0.23 -> -0.23 (cap 0.60, equal miss already binds).

## 3. Remedies measured (full 48 rows each)

All remedies are prototypes in `proto.patch`-style form (section 5). "Out" = rows outside +/-0.35 of the tail score (faulted rows counted as out). Worst over / under = largest and smallest cone offset of any zone in any row. Length = change of the hold-end hour (sum over 48 rows and the largest single row). Baseline: out 4, over +0.33, under -0.62, faults 0. Data: `docs/sim/data/c10weak_sweeps.csv`, `c10weak_sweeps_summary.txt`.

| remedy | out (rows) | worst over | worst under | length: largest row, sum | new faults |
|---|---|---|---|---|---|
| baseline | 4 (slow C10COOL60/150 x1 and x1.5) | +0.33 | -0.62 | 0, 0 | 0 |
| a. stretch limit 150% / 200% / 300% | 4 / 4 / 4 | +0.33 | -0.62 | +0.04 h (slow x1.5 FSCG1), +0.04 h | 0 |
| a'. lead back-off 7 C | 2 (C10COOL150 slow x1 -0.40, x1.5 -0.36) | +0.32 | -0.40 | +0.81 h (slow x1.5 C10RPL), +4.0 h | 0 |
| a'/b. lead back-off 6 C | 0 | +0.33 | -0.33 | +1.11 h, +5.3 h | 0 |
| a'/b. lead back-off 5 C | 0 | +0.33 | -0.31 | +1.42 h, +6.6 h | 0 |
| a'/b. lead back-off 4 C | 0 | +0.32 | -0.31 | +1.75 h, +7.9 h | 0 |
| a'/b. lead back-off 3 C | 0 | +0.32 | -0.30 | +2.09 h, +9.4 h | 0 |
| a'/b. lead back-off 0 C | 0 | +0.30 | -0.31 | +3.06 h, +14.2 h | 0 |
| back-off 5 C with stretch limit 200% | 0 | +0.33 | -0.31 | +1.42 h, +6.7 h | 0 (stretch changes nothing again) |
| c. weak zones held at the pre-end target 15 min into a rate-controlled cool without a tail hold | 10 (6 FSCG1 faulted + 4) | +0.33 | -0.54 | 0, -3.2 h (faults end firings early) | 6 (FSCG1 Pico S2 over setpoint) |
| c. 30 min | 12 | +0.39 | -0.45 | +0.05 h | 8 (6 FSCG1 S2, C10COOL150 slow x1 and x1.5 guard 1) |
| c. 60 min | 12 | +0.93 | -0.31 | +0.27 h | 9 (S2 and guard 1) |
| d. lead cap 0.40 (cap 0.30 is the owner's) | 5 | +0.37 | -0.53 | +0.13 h, +0.5 h | 0 |
| d. lead cap 0.45 | 5 | +0.38 | -0.48 | +0.20 h, +0.8 h | 0 |
| d. lead cap 0.60 | 5 | +0.39 | -0.46 | +0.22 h, +0.8 h | 0 |
| e. forecast bias -0.05 cone on E | 6 | +0.39 | -0.57 | +0.12 h, +0.9 h | 0 |
| e. forecast bias -0.10 cone on E | 8 | +0.43 | -0.53 | +0.24 h, +1.9 h | 0 |

The top zone's tail score of the four COOL rows plus C10RPL slow x1.5 for each (slow x1 COOL60, slow x1 COOL150, slow x1.5 COOL60, slow x1.5 COOL150, slow x1.5 C10RPL): baseline -0.55 -0.62 -0.53 -0.62 -0.23; back-off 7 C -0.33 -0.40 -0.31 -0.36 -0.17; 6 C -0.26 -0.33 -0.24 -0.30 -0.14; 5 C -0.23 -0.29 -0.21 -0.26 -0.12; 4 C -0.21 -0.24 -0.19 -0.22 -0.10; 3 C -0.18 -0.21 -0.16 -0.17 -0.08; 0 C -0.10 -0.11 -0.08 -0.07 -0.05; lead cap 0.60 -0.37 -0.46 -0.37 -0.45 -0.23; hold 30 min -0.45 -0.44 -0.45 -0.39 -0.23 (with faults); hold 60 min -0.23 -0.44 -0.27 -0.39 -0.23 (with faults).

### a. Stretch limit (hold the leads back longer on the final ramp)
No effect at 150 / 200 / 300%. The stretch cap (`WZR_CAP`) never binds in these rows; the lead cap fires first (hold-back 8670 to 18466 s of a budget of 68800 to 79100 s). The four COOL rows and C10RPL do not change at all; the largest move of any tail score in the 48 rows is 0.07 (a slow FSCG1 row, +0.04 h). Lifting the stretch limit is not a remedy for this class. Holding the leads back "longer" by making the back-off tighter (a', below) is.

### a' / b. The back-off size (the leads' target against the top)
The existing lead back-off holds the leads at the lowest held-back reading plus 10 C. The per-zone offset that centres the spread (task item b: lead target a few degrees lower, top at the full target) is exactly this number, because the back-off is applied to the leads' own setpoints and not to the top's, and only while a laggard holds the schedule near the peak (within 100 C of it). So a and b collapse into one knob here; the peak hold of C10COOL is 0 minutes, so there is no separate "hold" for b to act on, and for C10RPL (peak 1300 C reached at 50 C/h, then a 30 minute 1280 C hold) the effect is the same lock. Measured at 7 / 6 / 5 / 4 / 3 / 0 C (table above):

- With the back-off at 10 C the end rule ends by the lead cap (reason 2) with E +0.30 and S +0.62 to +0.65: the two cannot meet. At 5 C it ends by the equal miss (reason 1) in all five rows, E = S = +0.26 / +0.27 / +0.24 / +0.24 / +0.125 (back-off 3 C: +0.18 / +0.18 / +0.16 / +0.15 / +0.08). That is the owner's split working as intended: the miss is divided, the leads stay well under +0.30.
- 11 rows move by 0.05 cone or more in the best direction at 5 C: slow x1 and x1.5 C10COOL60 0.55 -> 0.23, 0.53 -> 0.21; C10COOL150 0.62 -> 0.29, 0.62 -> 0.26; slow C10RPL 0.23 -> 0.13 and 0.12; slow FSCG1 0.31 -> 0.20, 0.32 -> 0.18; nominal FSCG1 0.19 -> 0.10, 0.26 -> 0.09; fast x1.5 FSCG1 0.26 -> 0.21. No row grows by 0.05 or more. No row leaves the band; no fault; no Pico trip.
- Cost at 5 C: firing length (hold end) grows only on the slow plant: C10COOL60 +0.78 h (x1) and +1.00 h (x1.5), C10COOL150 +0.60 / +0.82 h, C10RPL +1.20 / +1.42 h, FSCG1 +0.11 / +0.17 h; every other row within 0.1 h. Sum over 48 rows +6.6 h. At 3 C +2.1 h on C10RPL slow x1.5; at 0 C +3.1 h (the leads then wait for the top at the same temperature). The tail score gains per hour added shrink below 5 C (top -0.23 at 5 C, -0.18 at 3 C, -0.10 at 0 C for the first COOL row), and the worst-case spread among the other rows stays at the existing slow x1.5 C6IRED / FSCG1 / QICA rows (about +0.33 / -0.31) which this knob does not touch.
- The hysteresis for releasing a held lead is half the back-off (`0.5 * WZR_LEAD_BACKOFF_C`): 2.5 C at 5 C, 1.5 C at 3 C, against a thermocouple noise of about 0.3 C in this plant. At 3 C and below the hysteresis is small against tube lag (15 to 437 s, TUBE_LAG_STUDY.md) and I did not test for chatter on a noisier real kiln; 5 C is the smallest value I would put forward.

### c. The weak zone keeps heating into the cool
Prototype: when the end rule ends the heating into a rate-controlled cool that has no tail hold, the weak zones' own setpoint stays at the pre-end target (capped at the programmed peak) for N minutes while the shared target (the leads) falls with the cool. Result: the top of the four COOL rows gains 0.00 to 0.10 (15 min), 0.08 to 0.23 (30 min) and 0.18 to 0.32 (60 min) in the tail score, and the rows that gain most are the ones guard 1 then faults (the tail score of a faulted row is not a finished firing). It is rejected on measured grounds, not by design preference:
- Guard 1 trips the weak top at 30 minutes on slow C10COOL150 x1 (19.36 h) and x1.5 (20.96 h), and at 60 minutes also on those two and on slow x1.5 C10COOL60 (top at duty 1.00, reading falling 2.6 to 3.8 C in 15 minutes while the leads cool next to it: "heating failed"); this is the WT-COOL-G12 mechanism, and the hold produces it on purpose.
- Pico S2 over setpoint trips FSCG1 on every plant at 15, 30 and 60 minutes (the zone at 1231 C against the setpoint the Pico knows, 1102.7 C + 75 C): the hold is not compatible with a protection that is not mine to change. This prototype did not try to restrict itself further than "no tail hold, cool follows the peak"; FSCG1's 999 C/h drop to its growth hold passes that test. A narrower trigger (C10 plans only) would avoid the S2 rows but not the guard 1 trips.
- At 60 minutes QICA nominal x1.5 over-fires (+0.93) and 24 rows are outside or faulted.
So c is not a remedy inside the existing guards. An earlier, cruder variant (hold at the unrestricted target, any plan with a cool) failed the same way, 22 to 31 rows out (`th15` .. `th60` in the sweep file).

### d. Lead cap +0.30 against the centred split (information)
Lifting the cap to 0.60 moves the four COOL tops only 0.16 to 0.18 (to -0.37 / -0.46 / -0.37 / -0.45) and pushes slow x1.5 C6IRED out of the band (the middle zone from +0.33 to +0.37); the four COOL rows then end by the equal miss at E = S = +0.46 and the leads finish at +0.39 (slow x1.5 C10COOL60) against the top at -0.37. The split the owner chose, with the existing back-off, cannot be centred by the cap: the spread to be shared is 0.75 cone (leads +0.20, top -0.55) and a centred split of that is +0.375 / -0.375, still just outside the band. Only a smaller spread (the back-off) brings both inside. At back-off 5 C the same rule with the same +0.30 cap gives leads about +0.13 and top -0.23.

### e. Forecast bias (added row)
E runs about 0.1 above the leads' final tail score (LOW-2). Subtracting 0.05 / 0.10 cone from E moves the COOL tops by +0.05 / +0.11 only, and (because it also shifts the equal-miss comparison) pushes 2 / 4 other rows out of the band and 4 / 17 rows by more than 0.05 the wrong way. Not worth a row of its own.

## 4. Recommendation

Lower the lead back-off, `WZR_LEAD_BACKOFF_C`, from 10 C to 5 C (profile_executor_weak_release.h:42; used at profile_executor_ramp_assist.c:1439 and :1441; tests that name the constant follow it: three prestart tests assert `lowest + WZR_LEAD_BACKOFF_C`, sim_tube_study.c:4070 allows `+ WZR_LEAD_BACKOFF_C + 2`; pins that depend on the size, e.g. brtf6slow 10.043 h, were not rerun). No other limit is touched: the +0.30 cap, the 75% hold floor, the finish-short outcome, the start gate and the 2x plan budget stay as they are.

- Measured effect (real-executor matrix, sim): rows outside +/-0.35 4 -> 0; faulted rows 0 -> 0; worst under-fire -0.62 -> -0.31 and worst over-fire +0.33 -> +0.33 (the remaining extremes are the untouched slow x1.5 C6IRED rows); 11 rows improve by 0.05 cone or more, none worsens by 0.05 or more; the weak top of the four C10COOL rows ends at -0.21 .. -0.29 and C10RPL at -0.12.
- Cost: slow-plant firings are 0.6 to 1.4 h longer at the hold end (about 3 to 5% of the firing; slow x1.5 C10RPL 35.33 -> 36.75 h, slow x1 C10COOL60 19.35 -> 20.13 h). The nominal and fast plants do not change by more than 0.1 h. The time is spent holding the leads 5 C instead of 10 C above the laggard.
- Risk to examine before building: (1) a tighter back-off makes the lead setpoint depend more on the lowest held-back reading, so a laggard whose thermocouple reads high by a few degrees (tube drift) is followed more closely; the effect on guard 4 on the leads (the earlier FSCG1 slow x1.5 guard 4 history is in ENDRULE2_STUDY) was not seen in this matrix at 5 C (0 faults) but only 6 plants were run; (2) the sim is about 3 times faster than the real kiln (project memory, 2026-12-19) and the back-off acts on temperature differences, not time, so the sizes carry over better than the hours do; the 0.6 to 1.4 h are for this plant; (3) the 5 C figure was not tested with a noisy or oscillating top sensor.
- Rows with an element fraction applied to the top (`RX_WEAK_FRAC=0.7`, nominal / fast / slow x1, profiles C10COOL60, C10COOL150, C10RPL; `docs/sim/data/c10weak_weakplants.txt`): where a firing finishes, back-off 5 C moves the top of nominal C10COOL60 / C10COOL150 at 0.7 from -0.64 / -0.66 to -0.24 / -0.25 (leads +0.21 / +0.26 unchanged); on the fast plant the top goes -0.09 / -0.16 -> -0.17 / -0.19 while the leads fall from +0.22 / +0.28 to +0.16 / +0.26 (spread smaller, all inside); the rows with fraction 0.5, slow plant with fraction 0.7, and nominal C10RPL at 0.7 do not finish or fault at guard 1 / guard 4 under both settings (identical rows); a weak enough element is a plant the firing cannot complete, which is not what this change is for. Nothing new faults.

If the coordinator wants more margin than "inside the band", 4 C costs +0.3 h more on the slow rows for +0.02 .. +0.04 cone; 6 C leaves C10COOL150 slow x1 at -0.33 (inside by 0.02) and costs 0.3 h less. 7 C is not enough (two rows stay at -0.40 / -0.36).

"No remedy inside the owner's limits" is not the result: the rule's limits (+0.30 cap, 75% floor, finish-short, start gate, 2x plan) are untouched by the recommendation. The cap does not bind once the spread is smaller. The stretch limit, the lead cap, a forecast bias and a hold into the cool were all measured and none gets the four rows inside without breaking another row or a guard.

## 5. What was prototyped, and how

- Harness (committed): `RX_STRETCH_PCT` (stretch limit, default 100 = production), definitions of the prototype variables `c10w_*` with the production values, refusal of the `C10W_*` switches in a build that is not a prototype build, self-check refuses them. REALEXEC_HARNESS.md documents the switches.
- Patch (not applied in the tree): `docs/sim/data/c10weak_proto.patch.txt` against the production sources. It turns `WZR_LEAD_BACKOFF_C` / `WZR_BACKSTOP_EXCESS_CONE` into variables, subtracts `c10w_ebias` from E, adds the weak-zone hold (`C10W_TOPHOLD_MIN`) to `weak_release_lead_tick` and its setpoint term to `zone_commanded_setpoint_c`. `git apply` it in a scratch worktree, build with `build_host_tests.ps1 -Only sim_realexec`, run `c10weak_matrix.sh` with `C10W_BO=5` etc. With the patch applied and no switch set the 48 rows are identical to the unpatched build (checked, proto_default vs baseline, all 48 rows).
- Back-off only acts while a laggard holds the schedule near the peak, as in production; the prototype changes the size, nothing else.

## 6. Not measured

- No target (ESP32) build, no bench, no real kiln. The recommendation is sim evidence on the owner_real tube plant, 6 variants.
- The back-off at 5 C was not run against fault injections (`RX_FAULT=...`), the rtclosed / ride-through rows, witness-on rows (`RX_WITNESS=1`), or the 12 built-in profiles outside the 8 matrix profiles.
- Host unit tests of the executor were not run with the constant changed (the three prestart tests that name it by constant follow it; the ones that pin numbers, if any, were not checked).
- C10COOL300 and other cool rates (the KNOWN_ISSUES WT-COOL text mentions a 300 C/h row, not in this matrix) were not run.
- The sensitivity of the result to a worse thermocouple (noise above 0.3 C, quantisation, tube lag at the real value) was not measured.
