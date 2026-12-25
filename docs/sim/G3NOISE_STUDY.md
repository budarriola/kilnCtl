# G3NOISE: guard 3 welded-relay false fault under reading noise, no current sensor

Host simulation only; no kiln or board was touched. Package G3NOISE, 2026-12-25, base origin/dev 3dea77fcb. Sections 1 to 9: measurement and remedy proposal (patch text only). **Remedy A is now built (section 10, G3NOISE-A)**; sections 1 to 9 describe the unmodified code and the patch texts. Every number is a sim number; the real kiln was not measured.

## 1. Summary

- Cause: guard 3's RATE path (`thermal_guard.c` lines 1014 to 1031 at 3dea77fcb) trips when one 60 s window of the reading rises by more than 1.0 C/min, in two consecutive windows that are not decaying, while the relay has been rendered off for the settle time.
  With uniform reading noise of p-p `N` C the difference of two readings one window apart reaches `N` C, so noise alone can exceed 1.0 C/min once `N` is above 1.0 C (it cannot at 1.0 C or less: the difference never exceeds `N`). The rate path has no noise allowance and no confirm count.
- The exposure is **not specific to weak kilns**. The onezone1a sweep only re-ran the 62 weak rows that finish short, so it saw 4. Over a wider grid (section 4) production guard 3 faults a healthy kiln with no current sensor in 130 of 360 one-zone runs and 76 of 120 three-zone runs at 2 C p-p (20 seeds each); at 1.0 C and below it never does. The ownerkiln nom plant never false-trips guard 3 on its h10 cone 6 row, but it ends on guard 1 under noise (section 4).
- Recommendation (section 7): remedy C (180 s sliding span plus a noise-aware threshold). 0 false faults in all 5220 runs of the grid (production 1548 of 5220, mode 1 31, A 33, B 0), +60 s on a real welded-relay detection at the default 0.3 C noise and at most +180 s / +4 C at 2 C noise; noise-free sim outputs unchanged except the pinned tick counts of 8 g3lag unit-test groups and the welded-SSR rows of the tube study.

## 2. Reproduction and timeline (task 1)

Harness: `sim_realexec` built from 3dea77fcb with the scratch patch (`g3noise_scratch.patch.txt`, mode 0 = production; mode 0 output is byte-identical to the unpatched build, checked on a row); the onezone1a noise sweep's environment (`RX_ONEZONE=1`, the `reh_v2_c*.txt` one-zone gains, `RX_PWR_X`, J7 shadow bias 0.4, `RX_NOCT=1`, `RX_NOISE_C=2`, default seed 0x1234567 = seed 0 here).
All four rows reproduce: v2 22000 power 0.8 and v2 44000 power 0.9, each with cone 10 hold 0 and hold 10 min (profiles 2 and 16): **guard 3 fault at 6481 s = 1 h 48 min, true sensor node 118 C**, message "heat commanded off 420s but temperature rose -0.5C (rate 1.02C/min) -- possible welded relay". Timelines (every rate window close, the last 130 seconds of readings, duty, margin baseline): `docs/sim/data/g3noise/timeline_*.txt` (regenerate with `g3noise_timeline.py`).

Row v2 22000 / 0.8 (the c10h0 and c10h10 rows are the same until the hold), the last heat-off stretch (armed at 6061 s, so `off_window_elapsed_s` counts from there):

| run second | `off_window_elapsed_s` | reading C | window rate C/min | previous window rate | trip? |
|---|---|---|---|---|---|
| 6361 | 300 (rate settle ends, baseline taken) | about 121 | | | |
| 6421 | 360 | 119.93 | -0.539 | invalid (first window) | no |
| 6481 | 420 | 120.95 | **+1.016** (limit 1.0) | -0.539, not decaying | **trip** |

The readings during those 120 s are 119.8 to 121.8 C (about +-1 C of noise around a true 118 to 120 C), commanded duty 0.06 to 0.17, `relay_held_off` true; the margin path is nowhere near (window delta -0.52 C against 20 C). In the v2 44000 / 0.9 rows the two windows are 6421 s (rate -0.562) and 6481 s (+1.016).
Earlier windows of the same firing close at 4861, 5521, 5581, 5641 s with rates 0.22, 0.39, -0.28, -0.18 (seed 0): the guard is exposed to a fresh draw each minute of every heat-off stretch.

## 3. The path and why these kilns, at this point of the firing (task 2)

Path (3dea77fcb numbering): arming `thermal_guard.c:907` (`commanded_duty <= 0 || relay_held_off`), rate settle `:996`, window close `:1012`, rate `:1014`, `decaying` `:1016`, `rate_blocked` (only with a current sensor that showed current, `ct_veto`) `:1018`, trip condition `:1023-1024`
(`runaway_prev_rate_valid && !decaying && rate > runaway_rate_cfg && !rate_blocked`), trip `:1031`; threshold `RUNAWAY_RATE_C_PER_MIN = 1.0` (`:29`), window `GUARD3_RATE_WINDOW_S = 60` (`:35`), settle `GUARD3_UNKNOWN_SETTLE_S = 300` (`:31`).
The noise satisfies `rate > 1.0`: a 60 s window rate is the difference of two readings, and a decaying test only compares window to window (`rate < 0.8 * previous`), which is false when the previous window was negative or small.

Why the early firing is exposed: the kiln sits at the 120 C target of the first segment of the cone 04 and cone 10 profiles (profiles 0, 2, 16; the cone 6 hold 10 min profile 15 has no such stretch and never trips). There the heat loss is tiny, the controller's duty is about 0.06 to 0.17, and the relay renderer turns whole 60 s windows OFF below the minimum on-time (`relay_held_off`, `profile_executor.c:2570`), so guard 3 sees a long stretch of "heat off" in which the true temperature is flat and only noise moves the reading.
The settle is the full 300 s there (`GUARD3_SETTLE_FULL_BELOW_C = 600`), then every minute is a draw. A uniform p-p `N` noise gives a window difference with a triangular density of half-width `N`; at 2 C the chance of one window above 1.0 C is 12.5 % (5.6 % at 1.5 C, 0 at 1.0 C), and the heat-off stretches last 20 to 80 minutes. Weak kilns hold at the lowest duty, which is why they were the first to show it; the healthy plants in section 4 show the same.
With a working current sensor `rate_blocked` removes the path; without one nothing does.

## 4. Margin (task 3)

Grid: noise 0 to 4 C p-p in 0.5 C steps, 20 seeds (seed k: `0x1234567 + 1000003 k`, k = 0 the harness default), no current sensor, whole firing through the real executor and the Pico guards (`sim_realexec`). Cells: (a) the four failing rows; (b) the one-zone healthy plants of the onezone study (v0 and v2, 22000 / 33000 / 44000, power 1.0) on cone 04 hold 0, cone 6 hold 10 min, cone 10 hold 10 min; (c) the 3-zone `reh3_v0_c33000` and `reh3_v2_c33000` plants (nominal x1.5 and slow x1.5) on the same three profiles; (d) ownerkiln nom (3 zones, `rxfile_fire_nom_ctoff.txt`, h10 cone 6, kiln max 1355 C; trusted to 600 C only, and a guard 3 trip in this row happens below 600 C only if it is a false one, none did).
Cell value = runs whose first trip is guard 3 / runs (a false fault: nothing is faulted in these firings). Production, mode 0:

| group | cells | 0.0 | 0.5 | 1.0 | 1.5 | 2.0 | 2.5 | 3.0 | 3.5 | 4.0 |
|---|---|---|---|---|---|---|---|---|---|---|
| (a) four failing plants (v2, no CT) | 4 | 0/80 | 0/80 | 0/80 | 4/80 | 22/80 | 30/80 | 38/80 | 34/80 | 44/80 |
| (b) healthy one-zone plants (6 plants x 3 profiles) | 18 | 0/360 | 0/360 | 0/360 | 35/360 | 130/360 | 157/360 | 191/360 | 207/360 | 209/360 |
| (c) standard 3-zone (reh3 v0, v2 x1.5; 3 profiles) | 6 | 0/120 | 0/120 | 0/120 | 52/120 | 76/120 | 79/120 | 80/120 | 80/120 | 80/120 |
| (d) ownerkiln nom 3-zone (h10 cone 6) | 1 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |

Noise 1.0 C and below: 0 false faults everywhere. 1.5 C: 4 / 80, 35 / 360, 52 / 120. The 2 C noise sweep of onezone1a (4 of 62) is the lower end because it only re-ran weak rows that finish short with the J7 rule.
Other guards that ended firings in the same grid (production; not guard 3; a separate noise exposure, not examined here): guard 1 in the weak rows from 1.5 C (8 of 80 at 2 C) and in the ownerkiln row from 2.0 C (2 of 20 at 2 C, 8 of 20 at 2.5 C, 12 to 19 of 20 from 3 C); guard 2 in a few three-zone and ownerkiln runs from 2.5 C. These runs would have continued past the guard 3 trip had it not fired, so group (a)'s guard 3 counts are slightly lower at 3 to 4 C than the unconstrained rate.

## 5. Remedies (task 4)

Built in the scratch copy only (`g3noise_scratch.patch.txt`: `G3N_MODE` selects; mode 0 is production). Each remedy also exists as its own compile-time-fixed patch text (same logic, mode constant, debug removed, other modes left as dead code): `g3noise_r1_confirm2.patch.txt` (mode 1), `g3noise_r2_span180.patch.txt` (A), `g3noise_r3_noiseaware.patch.txt` (B), `g3noise_r4_span_noiseaware.patch.txt` (C). All five were checked with `git apply --check` on 3dea77fcb; the standalone ones were not separately compiled (the measured builds are the combined scratch patch).
All keep the margin path, the CT path and the settle untouched; only the rate trip decision changes.

- Mode 1 (first probe, dropped): the rate trip must hold in two consecutive 60 s windows (confirm count 2).
- **A, 180 s sliding span** (`g3noise_r2_span180`): the rate is measured over the last three 60 s windows (180 s span, evaluated at every window close); needs three windows of history, so the first possible trip is the third close (one window later than today); the decay test uses the previous span rate. Noise in the rate falls by a factor of 3.
- **B, noise-aware threshold** (`g3noise_r3_noiseaware`): the threshold is `max(1.0, 3 sqrt(2) sigma_hat)` C/min, where `sigma_hat` is the reading noise from second differences of the 1 Hz readings over the heat-off window (`sum((x - 2 x1 + x2)^2) / (6 n)`; independent of any real slope; needs 60 samples, else production). At the default sim noise 0.3 C p-p `sigma_hat` is 0.087 C and the threshold stays 1.0, so every noise-free sim is unchanged by construction; at 2 C p-p it is 2.45 C/min.
- **C, A plus B**: span rate against `max(1.0, 3 sqrt(2) sigma_hat / span_min)`: for 3 min span the noise term is 3 times smaller than B's, so it only lifts the threshold above 1.0 for noise above about 2.45 C p-p.

False guard 3 faults over the task 3 grid (cells as in section 4; same seeds):

Production (repeated): see section 4.

| group | cells | 0.0 | 0.5 | 1.0 | 1.5 | 2.0 | 2.5 | 3.0 | 3.5 | 4.0 |
|---|---|---|---|---|---|---|---|---|---|---|
| (a) four failing plants (v2, no CT) | 4 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 |
| (b) healthy one-zone plants (6 plants x 3 profiles) | 18 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 3/360 | 2/360 | 8/360 |
| (c) standard 3-zone (reh3 v0, v2 x1.5; 3 profiles) | 6 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 1/120 | 2/120 | 5/120 | 10/120 |
| (d) ownerkiln nom 3-zone (h10 cone 6) | 1 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |

Mode 1 above; A (mode 2):

| group | cells | 0.0 | 0.5 | 1.0 | 1.5 | 2.0 | 2.5 | 3.0 | 3.5 | 4.0 |
|---|---|---|---|---|---|---|---|---|---|---|
| (a) four failing plants (v2, no CT) | 4 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 |
| (b) healthy one-zone plants (6 plants x 3 profiles) | 18 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 2/360 | 8/360 |
| (c) standard 3-zone (reh3 v0, v2 x1.5; 3 profiles) | 6 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 4/120 | 19/120 |
| (d) ownerkiln nom 3-zone (h10 cone 6) | 1 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |

B (mode 3):

| group | cells | 0.0 | 0.5 | 1.0 | 1.5 | 2.0 | 2.5 | 3.0 | 3.5 | 4.0 |
|---|---|---|---|---|---|---|---|---|---|---|
| (a) four failing plants (v2, no CT) | 4 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 |
| (b) healthy one-zone plants (6 plants x 3 profiles) | 18 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 |
| (c) standard 3-zone (reh3 v0, v2 x1.5; 3 profiles) | 6 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 |
| (d) ownerkiln nom 3-zone (h10 cone 6) | 1 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |

C (mode 4):

| group | cells | 0.0 | 0.5 | 1.0 | 1.5 | 2.0 | 2.5 | 3.0 | 3.5 | 4.0 |
|---|---|---|---|---|---|---|---|---|---|---|
| (a) four failing plants (v2, no CT) | 4 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 |
| (b) healthy one-zone plants (6 plants x 3 profiles) | 18 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 |
| (c) standard 3-zone (reh3 v0, v2 x1.5; 3 profiles) | 6 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 |
| (d) ownerkiln nom 3-zone (h10 cone 6) | 1 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |

### Detection of a real welded relay (zone 0 contact stuck on, no current sensor)

Rows: `RX_FAULT=weld` on zone 0 at the moment its TRUE sensor node reaches 300 / 600 / 1000 C on the ramp, or in the peak hold, h10 cone 6 (profile 15): one-zone v0 and v2 x1.5 plants, 3-zone v0 and v2 x1.5 plants, ownerkiln nom (the ownerkiln rows are trusted to 600 C; its detected rows are the 300 C injection). 3 seeds at the default 0.3 C noise and 10 seeds at 2.0 C.
**Without a current sensor guard 3 detects a welded relay in only part of the rows, in production and in every remedy**: in the rest the welded kiln finishes the firing or ends by another guard (list under the table). Where it does detect, it often does so only when heat is commanded off after the peak (3-zone rows: true 1150 C at the trip, 6000 to 25000 s after the injection), so the delays below are measured against already late detections. Detection counts are equal in production and all remedies in every row.

| plant | injection (true C) | noise | detected prod / n | prod delay s (min..max) | prod T at trip C | mode 1 extra delay s / C (max) | A extra delay s / C (max) | B extra delay s / C (max) | C extra delay s / C (max) | detected m1/A/B/C |
|---|---|---|---|---|---|---|---|---|---|---|
| one-zone v0 x1.5 | 300 | 0.3 | 3/3 | 670..673 | 352..352 | +0 / +0 | +0 / +0 | +0 / +0 | +0 / +0 | 3/3/3/3 |
| one-zone v0 x1.5 | 300 | 2.0 | 10/10 | 656..718 | 349..355 | +0 / +0 | +0 / +0 | +0 / +0 | +0 / +0 | 10/10/10/10 |
| one-zone v0 x1.5 | 600 | 0.3 | 3/3 | 1186..1244 | 668..671 | +0 / +0 | +0 / +0 | +0 / +0 | +0 / +0 | 3/3/3/3 |
| one-zone v0 x1.5 | 600 | 2.0 | 10/10 | 1169..1305 | 667..675 | +0 / +0 | +0 / +0 | +0 / +0 | +0 / +0 | 10/10/10/10 |
| one-zone v0 x1.5 | 1000 | 0.3 | 3/3 | 4294..4297 | 1146..1146 | +60 / +2 | +60 / +2 | +0 / +0 | +60 / +2 | 3/3/3/3 |
| one-zone v0 x1.5 | 1000 | 2.0 | 10/10 | 4394..4521 | 1149..1153 | +419 / +13 | +60 / +2 | +300 / +9 | +60 / +2 | 10/10/10/10 |
| one-zone v2 x1.5 | 300 | 0.3 | 3/3 | 827..832 | 355..356 | +0 / +0 | +0 / +0 | +0 / +0 | +0 / +0 | 3/3/3/3 |
| one-zone v2 x1.5 | 300 | 2.0 | 10/10 | 771..893 | 352..359 | +0 / +0 | +0 / +0 | +0 / +0 | +0 / +0 | 10/10/10/10 |
| ownerkiln nom 3-zone | 300 | 0.3 | 3/3 | 1568..1577 | 387..387 | +0 / +0 | +0 / +0 | +0 / +0 | +0 / +0 | 3/3/3/3 |
| ownerkiln nom 3-zone | 300 | 2.0 | 10/10 | 1560..1685 | 386..393 | +0 / +0 | +0 / +0 | +0 / +0 | +0 / +0 | 10/10/10/10 |
| 3-zone v0 x1.5 | 300 | 0.3 | 3/3 | 24550..24613 | 1152..1154 | +60 / +2 | +60 / +2 | +0 / +0 | +60 / +2 | 3/3/3/3 |
| 3-zone v0 x1.5 | 300 | 2.0 | 10/10 | 24744..25030 | 1157..1162 | +600 / +13 | +120 / +2 | +680 / +15 | +120 / +2 | 10/10/10/10 |
| 3-zone v0 x1.5 | 600 | 0.3 | 3/3 | 17414..17481 | 1153..1154 | +60 / +1 | +60 / +1 | +0 / +0 | +60 / +1 | 3/3/3/3 |
| 3-zone v0 x1.5 | 600 | 2.0 | 10/10 | 17681..17846 | 1158..1162 | +360 / +8 | +180 / +4 | +632 / +14 | +180 / +4 | 10/10/10/10 |
| 3-zone v0 x1.5 | 1000 | 0.3 | 3/3 | 5903..5972 | 1153..1154 | +60 / +1 | +60 / +1 | +0 / +0 | +60 / +1 | 3/3/3/3 |
| 3-zone v0 x1.5 | 1000 | 2.0 | 10/10 | 6165..6322 | 1158..1162 | +360 / +8 | +180 / +4 | +632 / +14 | +180 / +4 | 10/10/10/10 |

Rows never detected by guard 3 in production nor in any remedy (the welded kiln finished the firing or ended by another guard): 
3-zone v0 x1.5 @ hold, 3-zone v2 x1.5 @ 1000, 3-zone v2 x1.5 @ 300, 3-zone v2 x1.5 @ 600, 3-zone v2 x1.5 @ hold, one-zone v0 x1.5 @ hold, one-zone v2 x1.5 @ 1000, one-zone v2 x1.5 @ 600, one-zone v2 x1.5 @ hold, ownerkiln nom 3-zone @ 1000, ownerkiln nom 3-zone @ 600, ownerkiln nom 3-zone @ hold


Flags (a remedy that delays real detection by more than 60 s or 5 C of true temperature at any row): at the default 0.3 C noise A and C add exactly +60 s / +1 to +2 C (one window; within the limit, not above it) and B adds nothing. **At 2.0 C noise every remedy exceeds the limit in some rows**: mode 1 +600 s / +13 C, A and C +180 s / +4 C (3-zone v0 600 and 1000 C; +120 s / +2 C at 300 C; A and C stay under 5 C but over 60 s), B +680 s / +15 C. The 3-zone weld rows rise slowly (the neighbours share the heat) and the production guard already catches them late; B waits for a rate above 2.45 C/min, which these rows barely reach.

## 6. Existing outputs moved by each remedy (task 5)

Method: every sim exe built with the scratch patch, run with `G3N_MODE` 0 to 4 and default settings, text diffed against mode 0 after removing timing (`g3noise_identity.py`; summary and diffs in `docs/sim/data/g3noise/identity/`). Mode 0 equals production: the unpatched `sim_realexec` and the mode 0 scratch exe give identical text on a row, the host-test `main` passes 27684 / 27684 in mode 0.

| output | A (span 180) | B (noise-aware) | C (A plus B) | mode 1 |
|---|---|---|---|---|
| e3q (all gates, 4442 checks, KNOWN_FAIL lines) | no line moves | no line moves | no line moves | no line moves |
| m1 (sim_at_m1) | no line moves | no line moves | no line moves | no line moves |
| witness (sim_witness) | no line moves | no line moves | no line moves | no line moves |
| sim_firing_eval | no line moves | no line moves | no line moves | no line moves |
| realexec self-check (4 pinned rows, 290 lines) | no line moves | no line moves | no line moves | no line moves |
| tube study pins (sim_tube_study, 726 lines) | 20 lines move: the welded-SSR rows' ESP G3 detection second +60 s (e.g. bare tau 0 1250 C: 620 to 680 s; tube tau 60: 670 to 730 s) and the "G3 runaway, rate" cells of the guard table | none | same 20 lines as A | same 20 lines |
| host-test `main` (test_thermal_guard) | 24 failing pins (27660 / 27684): the tick-count pins of g3lag (b), (e) x3, (e2), (k), (l), (p), (s) x14, (s2) at `test_thermal_guard.c` lines 2613, 2930 to 2947, 3056 to 3185: each expects a trip one 60 s window earlier than the span rule gives | none (27684 / 27684; only two timing lines of a benchmark differ) | same 24 as A | 23 failing (27661 / 27684), same groups without (k) |

B moves no existing pin. A and C need the g3lag unit-test pins re-derived (trip tick +60) if shipped. Not re-run: the full `run_all_checks` suite (not allowed), the other realexec study tables (onezone, g1slow, capg4 and similar CSVs) whose welded-relay rows would also move +60 s under A and C; their numbers in other studies are unchanged because nothing was shipped. The e3q weld cases (autotune relay stage) did not move: that stage has its own weld check.

## 7. Ranked recommendation

1. **C: 180 s sliding span plus the noise-aware threshold.** Zero false faults in the whole grid (0 of 5220 runs against 1548 in production; 0 / 80, 0 / 360, 0 / 120, 0 / 20 in each group at every noise to 4 C). Real-weld detection +60 s / +2 C at the default noise and +180 s / +4 C at 2 C (A's cost; above the 60 s guideline at 2 C, below 5 C). Two existing outputs move (tube study welded-SSR second +60 s; g3lag unit pins one window later). Its noise term needs no tuning (3 sigma of the slope, built from the reading's own second differences).
2. **A alone.** Same detection cost, zero false faults up to 3.0 C, 2 of 360 and 8 of 360 (healthy one-zone) and 4 and 19 of 120 (3-zone) at 3.5 and 4.0 C. Choose it if the extra noise estimator is not wanted; 2 C is realistic and 3 C is not, so A already covers the stated noise. 
3. **B alone.** Zero false faults everywhere and no noise-free output moves at all (best for the byte-identity rule), but real welds in slow-rising rows are detected up to +680 s / +15 C later at 2 C noise because the threshold goes to 2.45 C/min. Choose it only if byte-identical sim outputs outweigh detection time. A plain confirm count (mode 1) is dominated by A in false faults and delay.

Whatever is built, keep the current-sensor path (it is the reliable weld detector: a kiln with a sensor is clean today) and tell the owner a no-sensor kiln detects a stuck-on relay late or not at all in many rows (section 5): that is an existing gap, not a regression of any remedy.

## 8. Limits of the evidence

- Reading noise is uniform white noise of the stated p-p added at the sensor read; real noise may be coloured or have outliers (spikes, a momentary TC drop). A momentary open reading is a held tick in the guard and does not enter the second-difference estimator or the span; this was not measured with spikes.
- Group (d) is one ownerkiln row (nom bracket, no sensor), trusted to 600 C only; it never false-tripped guard 3 and its welded rows are only detected at the 300 C injection. No other bracket was run.
- 3 seeds (0.3 C) and 10 seeds (2.0 C) per weld row; delays quoted are the maximum extra over the paired seeds. Weld rows beyond these plants and injections, and weld faults with half-power or partial-weld, were not run.
- The mode 0 to 3 sweeps ran on the first scratch build, mode 4 and the identity runs on a second build that adds only mode 4; a 1800-run spot check (fail and three groups, 5 seeds, modes 0 to 3) on the second build matched the first in all 1800 end seconds, trip seconds and guards.
- The remedies were built without the settle, margin or CT paths touched; interaction with a future change of those paths (another package edits `thermal_guard.c`) was not examined. The patches are against 3dea77fcb.
- No real kiln data. The 120 C hold duty and the relay-off rendering are plant-gain dependent; a kiln whose hold duty is above the minimum on-time never arms the window there.

## 9. Files and how to regenerate

Scripts (all under `docs/sim/data/g3noise/`): `g3noise_lib.py` (harness), `g3noise_timeline.py` (section 2), `g3noise_sweep.py` (section 4 and 5 false-fault grid, resumable), `g3noise_weld.py` (weld rows), `g3noise_identity.py` (section 6), `g3noise_tables.py` (tables). Data: `sweep_main.csv` (5220 runs x 5 modes = 26100 rows), `weld_main.csv` (260 rows x 5 modes), `tables_all.md`, `timeline_*.txt`, `identity/`.
Build: apply `g3noise_scratch.patch.txt` to `thermal_guard.c/.h` in a scratch worktree, `build_host_tests.ps1 -OutDir <dir> -Only "sim_realexec|sim_at_e3q|sim_at_m1|sim_witness|sim_tube_study|sim_firing_eval|test_thermal_guard"`, then
`python g3noise_sweep.py <dir>/kilnctl_host_tests_sim_realexec.exe sweep_main.csv --modes 0,1,2,3,4` (repeat until exit 0), `g3noise_weld.py ... --modes 0,1,2,3,4`, `g3noise_identity.py <dir> <out>`, `g3noise_tables.py .`. Revert the scratch patch by hand (`git apply -R`), never commit it applied.

## 10. As built (2026-12-25)

Remedy A is built in `thermal_guard.c/.h` (guard 3 rate path only; rows with a current sensor that showed current, `rate_blocked`, are untouched). Differences from the patch text `g3noise_r2_span180.patch.txt`, each forced by a pinned test or a measurement:

- **Coast guard on the first span verdict.** The patch trips at the third window close on the 180 s slope alone, so the pinned decaying coast of `g3lag (k)` (windows 3.0, 2.1, 1.47, 1.03 C/min, span slope 2.19) would trip. The build keeps that pin: the first verdict is held back when the last three windows each fall under 0.8 x the one before (two successive falls); from the second verdict on the span slopes are compared (0.8 rule on the span slope, as in the patch). A single-window comparison as the first-verdict gate was built first and measured: it is decided by the noise and cost up to +240 s / +5 C at 2.0 C noise (over the 180 s / 5 C limit); two successive falls costs at most +180 s / +4 C.
- **Invalid sample.** A tick with `sensor_ok` false adds no time to the rate window, so a window or span across it would overstate the slope. It restarts the span history, the current window (re-baselined on the next live tick) and the previous-window memory, so a momentary drop only delays a verdict. A **held** tick (`reading_held`) does not restart: it is never a window end point (tcdrop M1), its time is counted, and it repeats the last trusted value (it can understate a rise, never fake one); restarting on it would switch the rate path off for any kiln with a held tick in each window, which the pinned `L5/M1` test forbids.
- Every place that resets the guard 3 rate state (`thermal_guard_reset`, heat-off window start on both branches, on/off zone, heat on or written-on, invalid sample, rate baseline restart) also calls `guard3_span_reset`; ride-through and follow zones reach these through the same paths (their duty is not a held-off window). The detail text of the trip is unchanged (a longer text was cut by the 96-byte detail buffer).
- Memory: six new fields per zone guard state (two baselines, two durations, previous span slope, count, valid flag): +20 bytes of `thermal_guard_state_t` (364 to 384, measured with MSVC x64; zero-initialised by the existing `memset`), no `profile_exec_status_t` growth, no initialised static, no `.dram0.data`; a few float locals on the executor stack.

Tests (`test_thermal_guard.c`, section G3NOISE): flat 2.0 and 3.0 C p-p noise over 2 h held-off, 20 seeds each, no trip; 1.5 C/min real rise with 0.3 and 2.0 C noise over 20 seeds all trip, the latest trip tick pinned (0.3 C: tick 54, 2.0 C: tick 66, noise-free 47), and a noise-free 1.2 C/min rise trips while 0.9 C/min never does; span history reset at heat-on, on/off zone, invalid sample and `thermal_guard_reset`; one invalid sample at tick 40 delays a 1.5 C/min weld verdict to a restart plus three windows. Moved pins (each carries its before value in a comment): g3lag (b), (e) x4, (e2) rebuilt as three variants of two successive falls, (l), (p), (s) x15, (s2) in `test_thermal_guard.c`; `test_profile_executor_prestart.c` MED-1 (tick 40-46 to 46-52); `sim_cooldown_g4.c` full weld target 150 (70..90 to 130..150 s) and 20 percent weld target 25 (230..250 to 290..310 s).

### False faults of guard 3 on the real build (same grid as section 4: noise 0 to 4 C p-p, 20 seeds per cell, no current sensor; false faults / runs)

| group | cells | 0.0 | 0.5 | 1.0 | 1.5 | 2.0 | 2.5 | 3.0 | 3.5 | 4.0 |
|---|---|---|---|---|---|---|---|---|---|---|
| (a) four failing plants (v2, no CT) | 4 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 | 0/80 |
| (b) healthy one-zone plants (6 plants x 3 profiles) | 18 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 0/360 | 2/360 | 8/360 |
| (c) standard 3-zone (reh3 v0, v2 x1.5; 3 profiles) | 6 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 0/120 | 4/120 | 19/120 |
| (d) ownerkiln nom 3-zone (h10 cone 6) | 1 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |

Identical to remedy A's grid in section 4: 0 false guard 3 faults up to 3.0 C; 2 / 360 and 8 / 360 one-zone and 4 / 120 and 19 / 120 3-zone at 3.5 and 4.0 C (what remains open, ROADMAP G3NOISE). Production had 130 / 360 and 76 / 120 at 2.0 C.

### Detection of a real welded relay, real build against origin/dev 709c9eabe (same rows and seeds as section 5; delays are for the same seed)

| plant | injection | noise | dev detected / n | dev delay s | dev T at trip C | new detected | extra s (max) | extra C (max) | lost |
|---|---|---|---|---|---|---|---|---|---|
| one-zone v0 x1.5 | 300 | 0.3 | 3/3 | 670..673 | 352..352 | 3 (+0 new) | +0 | +0 | 0 |
| one-zone v0 x1.5 | 300 | 2.0 | 10/10 | 656..718 | 349..355 | 10 (+0 new) | +0 | +0 | 0 |
| one-zone v0 x1.5 | 600 | 0.3 | 3/3 | 1186..1244 | 668..671 | 3 (+0 new) | +0 | +0 | 0 |
| one-zone v0 x1.5 | 600 | 2.0 | 10/10 | 1169..1305 | 667..675 | 10 (+0 new) | +0 | +0 | 0 |
| one-zone v0 x1.5 | 1000 | 0.3 | 3/3 | 4294..4297 | 1146..1146 | 3 (+0 new) | +60 | +2 | 0 |
| one-zone v0 x1.5 | 1000 | 2.0 | 10/10 | 4394..4521 | 1149..1153 | 10 (+0 new) | +60 | +2 | 0 |
| one-zone v2 x1.5 | 300 | 0.3 | 3/3 | 827..832 | 355..356 | 3 (+0 new) | +0 | +0 | 0 |
| one-zone v2 x1.5 | 300 | 2.0 | 10/10 | 771..893 | 352..359 | 10 (+0 new) | +0 | +0 | 0 |
| ownerkiln nom 3-zone | 300 | 0.3 | 3/3 | 1568..1577 | 387..387 | 3 (+0 new) | +0 | +0 | 0 |
| ownerkiln nom 3-zone | 300 | 2.0 | 10/10 | 1560..1685 | 386..393 | 10 (+0 new) | +0 | +0 | 0 |
| 3-zone v0 x1.5 | 300 | 0.3 | 3/3 | 24550..24613 | 1152..1154 | 3 (+0 new) | +60 | +2 | 0 |
| 3-zone v0 x1.5 | 300 | 2.0 | 10/10 | 24744..25030 | 1157..1162 | 10 (+0 new) | +120 | +2 | 0 |
| 3-zone v0 x1.5 | 600 | 0.3 | 3/3 | 17414..17481 | 1153..1154 | 3 (+0 new) | +60 | +1 | 0 |
| 3-zone v0 x1.5 | 600 | 2.0 | 10/10 | 17681..17846 | 1158..1162 | 10 (+0 new) | +180 | +4 | 0 |
| 3-zone v0 x1.5 | 1000 | 0.3 | 3/3 | 5903..5972 | 1153..1154 | 3 (+0 new) | +60 | +1 | 0 |
| 3-zone v0 x1.5 | 1000 | 2.0 | 10/10 | 6165..6322 | 1158..1162 | 10 (+0 new) | +180 | +4 | 0 |

No weld that origin/dev detects is lost; no row is newly detected. Worst extra delay: **0.3 C noise +60 s / +2 C of true temperature; 2.0 C noise +180 s / +4 C** (3-zone v0 x1.5 injected at 600 and 1000 C). The limits (60 s / 2 C and 180 s / 4 C, STOP above 180 s / 5 C) hold. The peak-hold rows, one-zone v2 at 600 and 1000 C, 3-zone v2 at every injection and ownerkiln at 600 and 1000 C are not detected by guard 3 in either build (the existing gap, ROADMAP G3WELD-NOCT); data `asbuilt_weld_dev.csv`, `asbuilt_weld_new.csv`.

### Outputs moved against origin/dev (no noise)

`sim_at_e3q` (3342 lines), `sim_at_m1` (1155), `sim_witness` (1172), `sim_firing_eval` (83), `sim_realexec` self-check (290) and rows c6h10, c6h0, dead600, tcstep600 (brtf6slow and brtf6nom refuse to start in both): **0 diff lines**. `sim_tube_study`: 20 diff lines, all welded-SSR / G3 rate rows (+55 to +60 s) and the zone-seconds total of the g12study line that follows from the changed end of those runs: bare tau 0 620 to 680 s, tube tau 0 678 to 738, tube tau 60 670 to 730, tube tau(T) 669 to 729, fixed60 plant 841 to 901 (welded SSR at 1250 C, with the trip temperature 1289 to 1292 etc.), the 1250 C bare row 240 to 295 s, and the three tube rows of the summary table; full text `asbuilt_tube_study.diff` (before lines marked `-`). Nothing else moved. The tube study has no stored pin file; its numbers are printed only.

### Real kiln noise (read-only look at a log of the owner's first all-zones autotune, idle cool-down, last 6 h of rows, heat off, 10 s rows)

Slow trend removed with a 5 min centred median; statistics of the residual (C): thermocouple channels 1 and 2, the safety thermocouple and the enclosure sensor have values (zone columns and channel 0 are empty while idle).

| column | residual sd | p-p over 60 s, median / 99th pct | p-p over 180 s, median / 99th pct |
|---|---|---|---|
| ch1 | 0.032 | 0.080 / 0.210 | 0.120 / 0.250 |
| ch2 | 0.032 | 0.080 / 0.203 | 0.120 / 0.240 |
| safety thermocouple | 0.024 | 0.060 / 0.170 | 0.100 / 0.200 |
| enclosure | 0.027 | 0.070 / 0.120 | 0.100 / 0.160 |

The real idle noise is about 0.03 C rms and 0.2 to 0.25 C peak to peak in 180 s, ten times below the 2 C assumed here (and 4 times below the 1.0 C that the unmodified rule already tolerated); the 2 C case is a conservative margin, not an observed level (the log is a cool kiln at rest: noise while firing next to the elements was not measured). Script `g3noise_reallog_stats.py`.

### Negative tests (`tools/negtest.ps1`, the `test_thermal_guard` exe, pattern `FAIL .*test_thermal_guard.c`, -NoBaseline because the unrelated `test_kiln_cfg_store` checks of the same exe fail under concurrent host-test load; the unmutated build was run beforehand with no `test_thermal_guard.c` failure)

| mutation | caught by |
|---|---|
| span back to one window (`span_rate = rate`) | CAUGHT: the 2.0 and 3.0 C flat-noise no-trip tests |
| span history not reset on heat on | CAUGHT: reset pairing site 0 |
| invalid sample does not restart the span | CAUGHT: reset pairing site 2 and the invalid-sample weld test (tick 40) |
| threshold 1.0 loosened to 1.4 C/min | first run caught only incidentally by `L5/M1`, by no test written for this package; after adding the noise-free 1.2 / 0.9 C/min threshold pins it is CAUGHT by them |
| threshold 1.0 loosened to 1.6 C/min | CAUGHT: the 1.5 C/min noise weld tests and the latest-trip pins (and `L5/M1`) |

The first five-mutation run reported ERROR only because this session committed its rebase while the run was going (negtest's real-tree guard); its per-mutation verdicts were all CAUGHT (the 1.4 case as above), and the two threshold mutations were re-run on the final tree: ALL CAUGHT, real tree unchanged.

### Fix round after the first review (2026-12-25)

An Opus review of the build above found, and this round fixed or measured, the following. Data and drivers: `docs/sim/data/g3noise/` files `g3fix_*` and `asbuilt_*_fix.csv`.

1. **Coupled flag for each window of the span (fixed).** `coupled` was read only at the instant a window closed, but the verdict covers 180 s: when the neighbours' mean duty fell below 0.3 (ramp to hold corner), up to 3 min of neighbour-driven rise was judged as uncoupled. The guard state now keeps a coupled flag per stored window (`runaway_span_coupled[2]`, cleared in `guard3_span_reset`) and the span counts as coupled if any of its three windows was. Healthy zone off, neighbour duty falling 0.6 to 0.05, 0.3 C noise, 258 runs per row, false guard 3 faults (origin/dev / HEAD before this round / this round; `g3fix_neigh_table.txt`, driver `g3fix_drv2.c`):

| row (neighbour fall time, neighbour heating, heat lag) | origin/dev | HEAD before this round | this round |
|---|---|---|---|
| 950 C, 120 s, 1.5 C/min, 30 s | 45 | 219 | 0 |
| 950 C, 300 s, 1.5 C/min, 60 s | 62 | 223 | 0 |
| 950 C, 300 s, 2.0 C/min, 120 s | 235 | 258 | 87 |
| 300 C, 120 s, 1.1 C/min, 60 s | 32 | 106 | 0 |

   The full 72-row table is `g3fix_neigh_table.txt` (16 of the 72 rows keep faults and none is above origin/dev; the rows left with faults are lag 120 s with 1.5 to 2.0 C/min and the 600 s fall with 2.0 C/min, up to 153 of 258: heat that keeps arriving long after the neighbours cut is judged by a zone that no longer has coupling in its last three windows, and the rate alone cannot tell it from a weld; the 20 C margin is the limit there). The flags cost +4 bytes of `thermal_guard_state_t` (384 to 388, MSVC x64).
2. **Tests.** `g3lag (k)` now runs six windows, so the span decay test holds the verdicts of windows 4 and 5 (negtest: `span_decaying` forced false is caught); `(k2)` pins that the coast exception applies at the first verdict only (negtest: exception at every verdict is caught); `(k3)` pins the coupled span after the neighbours cut (negtest: flags ignored, second flag ignored, flags not shifted are all caught). The mutation "flags not cleared in `guard3_span_reset`" is an equivalent mutant: the flags are read only for windows that exist (`runaway_span_n`), and every flag read was written after the last reset, so the clear is hygiene that no test can see.
3. **Weld just above the threshold is slower than the sentence "at most 60 s / 2 C" says.** That sentence holds for the weld rows measured (section 5 rows, unchanged by this round: 260 rows, 0 lost, 0 trip seconds different from HEAD, extra 0.3 C noise +60 s / +2 C, 2.0 C +180 s / +4 C). A weld at 1.05 C/min with tau 3600 s and 0.3 C noise: mean trip 300 s before, 641 s now, worst 540 / 1380 s; with tau 1800 s mean 783 / 1798 s; the 20 C margin path stays the limit.
4. **Invalid samples (accepted).** An invalid sample every 45 to 181 s keeps the rate path from judging: a 1.5 C/min weld then trips at 795 s (248 s before) through the 20 C margin, 3 C/min at 398 s (245 s before). It needs roughly 20 percent dead time, because `tc_reading_hold` hides shorter dropouts. Accepted under the owner rule that a momentary thermocouple drop must never fault the kiln.
5. **Heat-off stretches that can no longer be judged.** Stretches of about 250 to 300 s (900 C and above) or 430 to 480 s (600 C and below) are too short for three windows after the settle; shorter ones never were judged.
6. **Weld on a zone whose neighbours have just cut their duty (new rows, `g3fix_neighcut_weld.txt`, driver `g3fix_drv3.c`).** Steady rise from 300 C in the zone, neighbour duty 0.6 until the cut then 0.05, full-power rate 8 C/min, 20 C margin, 258 runs per row (cut time 300 to 893 s, 3 seeds), all trip. Seconds after the cut, origin/dev mean (max) / HEAD / this round:

| weld rate, noise | origin/dev | HEAD | this round |
|---|---|---|---|
| 1.1 C/min, 0.3 C | 50 (180) | 49 (180) | 150 (180) |
| 1.5 C/min, 0.3 C | 24 (120) | 35 (180) | 99 (180) |
| 1.1 C/min, 2.0 C | 77 (297) | 78 (353) | 186 (377) |
| 1.5 C/min, 2.0 C | 38 (219) | 37 (279) | 94 (279) |
| 2.0 and 3.0 C/min, either noise | trips before the cut or at most 195 s after | same | same, worst 195 s (2.0 C/min, 2.0 C noise) |

   The rise at the trip never exceeds 20.2 C (the margin). Worst against origin/dev: +100 s mean, +80 s on the worst run (1.1 C/min, 2.0 C noise); inside the 300 s / 6 C stop limit.
7. **Coupled threshold from the span slope (item 6, tried).** the coupled threshold (`rate > 0.5 x full-power rate`) still uses the single-window `rate`, so one 2 C noise dip can veto a valid span verdict. Built as a scratch variant with `span_rate` there and run on the same 5220-run grid (`g3fix_item6_sweep_spanrate.csv`: every run has the same trip second and guard as the build above, so 0 added false faults) and on all 72 neighbour rows (identical counts). Coupled weld rows (`g3fix_coupled_weld.txt`, `g3fix_drv4.c`: neighbour duty 0.8, full-power rate 8 C/min, welds of 4.2 to 6.0 C/min, 300 seeds, margin off): trip mean/max in s, origin/dev, this round, with `span_rate`: 4.2 C/min 0.3 C noise 423/480, 484/540, 480/480; 4.2 C/min 2.0 C noise 453/600, 510/660, 496/660; 4.5 C/min 2.0 C noise 443/540, 498/600, 485/540; 6.0 C/min 480 both. **Not adopted**: it is clean but gains at most 14 s of mean delay and nothing at the worst run, and adopting it would need the noise-free `sim_at_e3q`, `sim_at_m1`, `sim_witness` and `sim_firing_eval` outputs re-compared; the numbers are recorded for a later round.
8. **Data.** The noise grid of the table above (5220 runs, real build, `g3noise_sweep.py ... --modes 2`) is committed as `asbuilt_sweep_fix.csv`; it equals the table of the build above cell for cell (0 false guard 3 faults to 3.0 C; 2 / 360, 8 / 360, 4 / 120, 19 / 120 at 3.5 and 4.0 C). The older `sweep_main.csv` mode 2 rows are the scratch build of remedy A without the first-verdict coast exception and without this round's flags; they are not the as-built data. The weld rows of this round are `asbuilt_weld_fix.csv` (same rows and seeds as `asbuilt_weld_dev.csv`).
