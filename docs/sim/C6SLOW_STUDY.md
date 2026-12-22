# c6slow study (2026-12-21): why the hand mirror's slow cone 6 row was wrong

Base: b8086f948 plus the realexec harness (da129e4c9, 21ca7ecae, cherry-picked). Measurement and test/sim code only; no production file changed.

## 1. Why the mirror's arrival gate waited 0 s (three mirror defects, none in firmware)
Real executor (sim_realexec, rehearsal gains, slow x1, plain cone 6): ends 9.66 h, arrival wait 1389 s, cone +0.16 / +0.25 / -0.37. Mirror as rehearsed: 9.25 h, wait 0 s, -0.64 / +0.01 / -0.91. First divergence found by dumping both sides tick by tick: setpoint at 27000 s equal (1114.6 vs 1115), then the real setpoint sits at 1122.2 from 27360 s to 28700 s (dwell 1, gate_waited 1, zones 1099..1118 C against 1122) while the mirror runs on to the next segment at once.
1. No dwell at an intermediate hold-0 segment end. The real executor enters a dwell at the end of every ZONE_RAMP segment (profile_executor.c:1795 sets dwelling, the dwelling branch calls arrival_gate_tick at :1847) and the gate holds the setpoint until every zone is within 3 C or stalled. The mirror built a 1 s dwell phase only for the peak segment (sim_firing_eval.c:680, `dwell1s_seg == s`), so the 1122 C corner of the cone 6 plan (150 C/h to 1122, then 60 C/h) had no gate: 1050 s of gate wait missing.
2. The peak's own 1 s dwell was dropped. `total_sched = (long)(t_cursor / dt_s)` (sim_firing_eval.c:691) floors the 1 s hold away when the ramp ends between ticks; session_at_end then ended the run before the dwell tick (the rehearsal's "gate 0.00 h" on cone 6 and cone 10 rows, but 0.15 h on cone 04: a rounding coin flip).
3. Zone relay windows in phase. profile_executor_run.c:1413 staggers PID zones' windows by rank*window/n (heater_output_seed_phase); the mirror had all zones switching together (heater_output_reset only, sim_firing_eval.c:703), so the 60 s ripple of the three readings peaked together and "all zones within 3 C" was true for one tick, ending the gate at once. Real zones are 20 s apart, so the gate waits for a calm moment (546 to 780 s on nominal/fast, 1389 s on slow).
Not a difference: weak-zone release is on in both (cfg.weak_release_on / s_exec.wzr); both see the PWM ripple on the true node and the quantised reading (the real harness readings carry it too, same plant).
Fix (default on, test/sim code only): dwell phase for every hold-0 segment when dwell1s_on (sim_firing_eval.c:680), +2 ticks of schedule so the dwell runs (:693), seed_phase in sfe_open when cfg.stagger_windows (set by sim_tube_study firing(); the autotune sims do not set it and are unchanged). KILN_SFE_OLDMIRROR=1 restores the old behaviour for comparison.

## 2. Mirror after the fix against the real executor (plain cone 6 / cone 10, six plants; hours, cone bot / mid / top, signed + = over-fired)
| plant | profile | real h | real cone | mirror h | mirror cone |
|---|---|---|---|---|---|
| nominal x1 | 6 | 9.223 | +0.19 +0.21 +0.20 | 9.18 | +0.20 +0.22 +0.21 |
| fast x1 | 6 | 9.338 | +0.25 +0.27 +0.26 | 9.36 | +0.24 +0.27 +0.26 |
| slow x1 | 6 | 9.661 | +0.16 +0.25 -0.37 | 9.67 | +0.17 +0.26 -0.35 |
| nominal x1.5 | 6 | 10.046 | -0.05 -0.03 -0.04 | 10.05 | -0.04 -0.01 -0.01 |
| fast x1.5 | 6 | 9.642 | -0.06 -0.04 -0.04 | 9.65 | -0.06 -0.03 -0.04 |
| slow x1.5 | 6 | 11.536 | -0.28 +0.26 -0.57 | 11.53 | -0.30 +0.26 -0.58 |
| nominal x1 | 10 | 14.756 | +0.24 +0.26 +0.24 | 14.76 | +0.25 +0.27 +0.25 |
| fast x1 | 10 | 14.789 | +0.30 +0.34 +0.31 | 14.82 | +0.36 +0.39 +0.37 |
| slow x1 | 10 | 16.094 | +0.23 +0.28 -0.63 | 16.10 | +0.23 +0.28 -0.63 |
| nominal x1.5 | 10 | 14.847 | -0.05 -0.04 -0.05 | 14.85 | -0.04 -0.02 -0.03 |
| fast x1.5 | 10 | 14.829 | +0.32 +0.34 +0.32 | 14.87 | +0.40 +0.43 +0.41 |
| slow x1.5 | 10 | 17.844 | +0.21 +0.28 -0.59 | 17.84 | +0.21 +0.28 -0.59 |
All cone 6 rows agree within 0.03 cone and 0.05 h. Cone 10 within 0.1 except fast x1.5 (0.08-0.09) and fast x1 (0.06-0.08); the mirror is a little hotter there (not diagnosed).

## 3. Real executor, rows outside +/-0.35 cone, and the weak-zone rule
Outside: slow x1 cone 6 top -0.37 (mid +0.25, bottom +0.16); slow x1 cone 10 top -0.63 (+0.23, +0.28); slow x1.5 cone 6 bottom -0.28 / mid +0.26 / top -0.57 (top outside); slow x1.5 cone 10 top -0.59 (+0.21, +0.28). Fast x1 cone 10 mid +0.34 and fast x1.5 cone 10 mid +0.34 are inside by 0.01. Nothing else is outside; no over-fire above +0.35 and no trips on the six plants.
Rule (s_exec.wzr at the end, sim_realexec WZR line): the four slow rows ended by the lead cap, reason 2: slow x1 cone 6 E +0.301 against S 0.398 (hold-back 3722 s, mask 5), slow x1 cone 10 E +0.300 / S 0.663 (7454 s, mask 4), slow x1.5 cone 6 E +0.300 / S 0.604 (19536 s), slow x1.5 cone 10 E +0.301 / S 0.622 (19887 s). So the miss was split as designed: the leads end at the +0.30 cap and the laggard (top, plus bottom on cone 6) keeps the rest; the top of a slow kiln at cone 10 sits at duty 1.0 at 1244-1250 C, the kiln lacks power for the programmed rate at the top end. Nominal x1.5 and fast x1.5 cone 6 ended by equal miss (E 0.10 / S 0.09, reason 1) inside the band. Forecast S (0.40 / 0.60) understates the true top miss (0.37 / 0.57) only slightly now; with the old mirror it understated it by 0.3 cone.

## 4. Candidate prototypes (stopped at the coordinator's request; results on the OLD mirror, so only the direction counts)
End-of-hold extension (a, b) never acts: the arrival gate plus the lead cap already hold the dwell until E reaches +0.30, so no row changed (env KILN_C6_EXT=a|b). A narrower lag band near the peak (KILN_C6_PEAKBAND) moved old-mirror slow x1 cone 6 to +0.03 / +0.27 / -0.34 but left cone 10 slow unchanged and blew up the slow C10COOL / C10RPL rows when a programmed cool follows (excluded since). Mode c (leads off after the rule's end, laggards go on, KILN_C6_EXT=c) lifted the top 0.3 cone at the price of the lead rising to +0.38. None was re-run on the fixed mirror; none is recommended.

## 5. Default sims that move because of the fix (rebased onto dev 565cd07f6, 2026-12-22)
The three mirror fixes are separately switchable for comparison: KILN_SFE_OLDMIRROR=1 turns all off, or letters d (dwell at every hold-0 segment end), t (dwell tick kept), s (staggered zone windows). Measured on sim_tube_study (the only executable whose output moves; sim_firing_eval, sim_autotune_ab, sim_at_fake_exec and sim_at_m1 are byte-identical, they do not set dwell1s_on or stagger_windows together): every pin move below disappears with s switched off and none moves with only d or t switched off, so the cause of every moved pin is the staggered zone windows of profile_executor_run.c:1413 (the tube study firing now uses them; the dwell fixes move the cone tables a little but no pin). Old = dev tip, new = this change.
| pin | old | new | cause |
|---|---|---|---|
| "K4 open 600 C" floor pin (want 437 s +-30) | 437 s | 557 s (want re-pinned 557) | staggered windows; coordinator ruling 2026-12-22 (437 -> 556) |
| g12study noisy-frozen, tube tau(T) 1150 C last ramp + hold, CT off and on | 867 s / 1204 C (pin 868 s / 1203 C) | 935 s / 1208 C (pin 935 s / 1203 C, +15 C unchanged) | staggered windows; coordinator ruling (866 -> 934, 1204 -> 1208) |
| endrule2 pin slow C10COOL (B column), trips over the whole run | 0 | 1: guard 1 on the top zone at 18.63 h, rd 1261.9 sp 1282.9 duty 1.00, rose 2.42 C in 15 min (need 7.5 C); tail cone +0.18 / +0.20 / -0.61 unchanged | staggered windows (with all windows in phase the zone never trips). Pin loosened to AT MOST 1. FINDING: a guard 1 trip on a slow plant in the plan tail at the duty rail |
| endrule2 pin slow C10COOLIO tail cone | +0.10 / +0.12 / -0.32 | +0.22 / +0.23 / -0.24 | staggered windows; pin centre moved, tolerance +-0.08 kept |
| same row, trips (before the scored end) | 5 (0) | 6 (1) | staggered windows; pin loosened to at most 6 and at most 1 before the end. FINDING: the extra trip is before the end of the hold |
Also moved inside tolerance: dead element 573 -> 575 s, noisy frozen 701 -> 701 s (tube floor pins). Table rows of slow C10RPL, C10COOL (A/B tails) and others shift by 0.01 to 0.1 cone; the new numbers are in the sim_tube_study output (compare with KILN_SFE_OLDMIRROR=1).

## Not done
Question 5 of phase 1 (the user text at the end of a short firing) and the cool-profile candidate rows; sim_at_e3q comparison; every cone 10 mirror gap above 0.06; the 5-minute timelines for the other five plants; any real-kiln data.
