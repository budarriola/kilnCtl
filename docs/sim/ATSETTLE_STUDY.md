# ATSETTLE: the settle at the test level of the all-zones autotune

Two studies. The first (2026-12-26, below) is the owner's request "let the kiln's behaviour decide, reduce the settle" and ends with a recommendation. The second (2026-12-21, at the end) is the earlier parked study of the cause and of the integral-time candidates. Study of 2026-12-26: prototype only, host simulation, no kiln was contacted (the real run's log was only read); the shipped behaviour is unchanged in what this commit contains. Data in `docs/sim/data/atsettle/`.

## Summary of 2026-12-26

- **What makes the settle long.** Today the dwell does not start until every zone's 5 min mean reading has been within 1.5 C of T_test for 5 min (`AZ_BAND_C`, `AZ_BAND_SAMPLES` in `firmware/KilnFW/App/drivers/control/autotune_engine_internal.h:1223`, `az_ws_band_step` in `firmware/KilnFW/App/drivers/control/autotune_engine_allzones_fit.c:745`, 4 h limit `AZ_SETTLE_MAX_SAMPLES` `autotune_engine_internal.h:1225` then DWELL_NONE at `firmware/KilnFW/App/drivers/control/autotune_engine_allzones.c:1218`). On the ownerkiln plant the last zone out of band is always the middle zone, always above T_test: +5 to +9.5 C at arrival, falling by 1 to 3 C/h while its duty falls from about 0.34 to 0.25. The bottom and top zones are within 1.5 C after 1 to 2 h. The tail is not integral wind-up that a correction could remove (section 2, candidate a): the energy-balance hold duty `u - slope/k'` differs from the delivered duty by 0.003 to 0.008 during the whole tail. It is the slow stored heat of the neighbours behind the tubes. The same pattern is in the real hold of 2026-12-25 (top and middle 8 to 10 C over the setpoint, creeping back 1 to 2 C in 50 min with a duty that falls slowly).
- **Where the time really goes.** The settle is not wasted time only: the dwell's own test needs the hold duty of the slowest zone to be stationary and its fitted u_inf converged, and on the ownerkiln plant that takes about 4.4 h from arrival at the cone 6 level whatever the rule (today 2.85 h settle + 1.6 h dwell; with an early start the dwell reaches the same point at the same time). So the saving exists where the dwell's own stationarity comes earlier than the 1.5 C band does (default level, the e3q presets), and is zero at the cone 6 level of the nominal kiln.
- **Recommended rule (patch text `recommended_change.patch.txt`, size M, not shipped).** End the settle when, after at least 20 min, every zone's 5 min mean is within 10 C of T_test and every zone's 10 min slope is at most 3 C/h, and store the level really measured (mean of the zones) as T_test with the offset reported; and let the dwell's stop rule run on a rolling 90 min window (the oldest 10 min fall off when it fails) with an 8 h elapsed limit instead of the 4 h store. Setpoint, PID and integral are not touched.
- **Minutes saved.** ownerkiln nominal, default level: 112 min (settle 3.66 h to 0.64 h; run 14:32 h to 12:40 h; stored result unchanged, gains Kp/Ti 0.0182/4004, 0.0066/14703, 0.0198/3873 today and 0.0180/4037, 0.0067/14546, 0.0197/3897 with the rule, within 2.5 %); ownerkiln low, default level: 227 min and a refused result becomes storable; high, default: 19 min; nominal cone 6: 0 min (+2); as-run plant, default level: 0 min (stored, later by 0 to 99 min over three noise draws, one draw refused). One-zone nominal: 99 min at the default level, 0 at cone 6. Stock e3q presets, 5 seeds: settle 38 to 15 min on average, run time -0.31 h on average, -2.6 h at best (big, coupled and dead-time presets), +1.3 h at worst (two `size_6h_3z` seeds that were refused today and now complete).
- **Worse or moved.** Nothing that stops, trips or is refused newly in the e3q sweep; the closed loop (cone excess) moves on no preset by more than 0.05 for the recommended rule; five seed-rows change result kind, all for the better. The e3q gates are not met without re-ruling (aux-on run-length check in 14 presets, five known-shift bounds, the pooled over-excess), see section 3.3 and the patch notes. One ownerkiln row gets worse: as-run default level (stored to refused in one of three noise draws; 0 min saved on the others). The stored level is offset from the stated level by up to +5.2 / -5.8 C (e3q) and +6 C (one-zone default), +2.4 C on the nominal ownerkiln row.
- **Other candidates.** (a) integral correction at arrival: not worth it, measured bound 0.003 to 0.008 duty; my sim re-seed run produced an undershoot of 6 to 8 C that I did not explain, so (a) was NOT shown to fail by a clean experiment (section 2). (b) moving the shared hold level to where the zones are: cannot work because the zones are 3 to 6 C apart; all 8 ownerkiln rows are refused. (d) dwell from the start of the settle (D-roll): saves 205 to 325 min on the ownerkiln default-level rows and 0.55 h on the e3q presets, but the level offset is up to -9.6 C, the nominal middle-zone gains move by about 20 % (Kp 0.0066 to 0.0079, Ti 14703 to 12174 s), and it turns the one-zone cone 6 row from stored to quick; at a 3 C limit the saving falls to 4 min (nominal default) and 6 min (as-run), 131 min (high) and 278 min (low).

## What is real and what is simulated

| item | source |
| --- | --- |
| the first 36 min of the settle of the real run at 948.5 C (arrival 06:24:15Z on 2026-12-26), `real_settle.csv` | **measured**, the owner's 3-zone kiln, read only; the run was still going, so the real settle length is NOT known |
| everything else: ownerkiln plant rows, one-zone rows, e3q presets, all candidate results | **simulated** (host sim, not kiln-verified); ownerkiln rows are one deterministic draw (sensor noise 0.3 C), e3q rows are 5 seeds |
| the real settle at the test level compared with the simulation | partial, section 4 |

No kiln was contacted. `logs/kiln_runs/autotune_2026-12-25/readings.csv` was only read; `real_settle.csv` holds elapsed seconds, three readings, three duties, the setpoint and the engine phase, nothing else.

## 1. The settle per plant today (Q1)

`q1_ownerkiln_tail.txt` (unmodified rule, current sensors on, one deterministic row per bracket and level; error is the 5 min mean reading minus T_test, slope the 10 min least-squares slope, duty the delivered duty, each per zone bottom | middle | top):

| bracket, level | settle | last zone | peak error | at 1 h | at 3 h |
| --- | --- | --- | --- | --- | --- |
| nominal, default 948.5 C | 3.66 h | middle | +5.9 C | +1.2/-0.1/0.76 , +5.4/-1.7/0.31 , +0.5/+0.7/0.82 | +0.1/-0.1/0.77 , +1.8/-0.9/0.25 , -0.3/+0.1/0.83 |
| nominal, cone 6 (976 C reached) | 2.85 h | middle | +6.5 C | -0.6 , +2.7/-0.6/0.30 , -1.3 | -0.2 , +1.6/-0.7/0.26 , -0.4 |
| low, default | 2.90 h | middle | +6.4 C | +2.4 , +5.5/-2.7/0.28 , +3.1 | +0.4 , +1.7 , +0.5 |
| high, default | 3.76 h | middle | +5.7 C | +1.2 , +5.5/-2.0/0.34 , -1.4 | +0.1 , +2.1/-0.6/0.27 , -0.8 |
| as-run, default (779 C reached) | 3.26 h | middle | +9.5 C | -2.2 , +3.3/-0.9/0.25 , -3.1 | -0.4 , +1.5/-1.1/0.19 , -0.8 |

The condition that ends the settle is always the middle zone coming within 1.5 C from above. Over the stock e3q presets (`e3q_m0.csv`, 5 seeds) the settle is short for most (median 9 min, 93 of 130 runs reach a settle) and long for a few: `big_uncoupled`, `big_coupling_vstrong`, `big_dead_time_x2`, `size_3h_3z_b20`, small tau 30 and 60 at power 0.7 take 1.0 to 2.1 h (27 of 93 runs over 1 h).

Compared with the real kiln (section 4): the real zones also arrive a few degrees apart and then the top and middle sit above and the bottom below the setpoint (kiln order: z0 = top, z1 = middle, z2 = bottom). The real bottom zone, the weak one, is below T_test by 3 to 12 C for the first half hour, which the ownerkiln brackets do not reproduce.

## 2. Candidates and how they were built (Q2)

All candidates are host-only prototype hooks in the engine (`prototype_hooks.patch`, env `KILN_ATSET_MODE` bits: 1 accept stationarity, 2 store the measured level, 4 start the dwell early, 8 integral correction, 16 move the shared level, 32 rolling dwell window; `KILN_ATSET_SLOPE`, `KILN_ATSET_OFF`, `KILN_ATSET_MIN`, `KILN_ATSET_DWN`). Mode 0 is today's behaviour byte for byte.

- **a, integral correction at arrival.** The existing function is `seed_bumpless_with_ff` (`firmware/KilnFW/App/drivers/control/profile_executor_feedforward.c:693`), which the sim reaches through `sfe_hold_now(..., seed_u)` and a new `sfe_reseed`. The engine computed `u_hold = u - slope/k'` per zone once, when all zones had turned (above T_test, slope at or under 0). Result: u_hold equals the delivered duty within 0.003 to 0.008 (printed: 0.763 / 0.308 / 0.817 against 0.758 / 0.300 / 0.817), so a bumpless correction to the energy-balance duty changes nothing; the tail is stored heat, not integral. The reseed fired only in the two rows where all zones had turned (nominal default and low default); in both the reseed was followed by a 6 to 8 C undershoot of bottom and top and a refused run (mode 8, `ok_summary_8.txt`: nominal default stored to refused); the seeded duty was right, the cause of the drop after it was not found, so the experiment is not evidence about a correct implementation. A deliberately lower seed (duty below u_hold) is the short-integral-time idea of the earlier study, which tripped bring-up guard 1.
- **b, move the shared level.** At a stationary settle (all zones under 3 C/h) the shared hold level moved to the mean of the zones and the duty was seeded (mode 16). The zones are 3 to 6 C apart (middle above, top and bottom around the level), so the in-band test (1.5 C for every zone) never passes: all eight ownerkiln rows with a settle end with no dwell result (`ok_summary_16.txt`; four stored rows become refused) and one extra guard trip appears. Per-zone hold targets do not exist in the autotune (one shared level), so b was not taken further.
- **c, accept stationarity (modes 3 and 35).** After 20 min of settle every zone's 5 min mean within 10 C of T_test and every 10 min slope at or under 3 C/h; the dwell starts, the stored T_test is the measured mean (reported). Mode 3 alone: the dwell test then ran on a window that still contained the decay of the middle zone, which stretched the fitted time constant; three of the eight ownerkiln rows got worse (stored to refused: nominal cone 6, as-run default, high default). Mode 35 adds the rolling window (below) and removed those.
- **d, count the settle towards the dwell (modes 4, 36).** The dwell starts 10 min after arrival (zones within the offset limit), mode 36 with the rolling window. Strongest saving, largest level offset.
- **The rolling dwell window (bit 32), the part that makes c and d work.** When the dwell's stop rule fails on a 90 min or longer window, the oldest 10 min are dropped and the rule is tried again at the next 10 min check on the newer 90 min; the limit is 8 h elapsed (today 4 h settle + 4 h dwell) instead of the 4 h store. The fits, stationarity test and convergence test are the existing ones. Without it (modes 3, 4, 4x, 3x) nominal at cone 6 is refused and as-run default or high default are refused; with it every row that is stored today is stored, apart from the as-run default row (section 3).

Settings tried: limit 10 C (modes 35, 36), 6 C and 3 C (mode 36, `36o6`, `36o3`), dwell store 4 h and 5 h and elapsed limit 8 h (`3x`, `4x`, `35d`, `36d`).

## 3. Results (Q3)

### 3.1 ownerkiln plant (current sensors on; off gives the same rows, except as-run which trips today)

Settle and end of the whole run (including the relay phase), T_test as stored, result. `ok_all.csv`, `ok_summary_*.txt`; today = unmodified rule.

| bracket, level | today | C-roll (recommended) | D-roll 10 C | D-roll 3 C |
| --- | --- | --- | --- | --- |
| nominal default | 3.66 h / 14:32 h, 948 C, stored | 0.64 h / 12:40 h, 949 C, stored | 0.16 h / 11:07 h, 946 C, stored | 2.1 h / 14:28 h, 949 C, stored |
| low default | 2.9 h / 15:16 h, 948 C, refused | 0.56 h / 11:29 h, 950 C, stored | 0.16 h / 10:38 h, 949 C, stored | 0.16 h / 10:38 h, 949 C, stored |
| high default | 3.76 h / 15:12 h, 948 C, stored | 0.95 h / 14:53 h, 949 C, stored | 0.22 h / 10:29 h, 945 C, stored | 2.41 h / 13:01 h, 949 C, stored |
| as-run default | 3.26 h / 14:14 h, 779 C, stored | 0.59 h / 15:34 h, 779 C, **refused** | 0.17 h / 8:49 h, 782 C, stored | 1.34 h / 14:08 h, 779 C, stored |
| nominal cone 6 | 2.85 h / 13:38 h, 976 C, stored | 0.54 h / 13:40 h, 976 C, stored | 0.17 h / 15:07 h, 976 C, stored | 0.56 h / 13:41 h, 976 C, stored |
| low cone 6 | 3.07 h / 16:00 h, refused | 0.41 h / 14:12 h, stored | 0.17 h / 15:49 h, quick | 1.45 h / 15:46 h, quick |
| high cone 6 | 2.05 h / 14:36 h, refused | 0.49 h / 12:52 h, stored | 0.17 h / 14:43 h, stored | 0.36 h / 12:44 h, stored |
| as-run cone 6 | stops before the settle, refused | same | same | same |

(low and high at cone 6 are brackets that cannot reach that level: the tested level is the reachable one, 1012 and 931 C. Their "stored" results are new results where today the autotune refuses; they were not examined for accuracy beyond the same acceptance rules.) "Stored" = kinds SKIPPED (saveable on request) as today; gains of the stored nominal default row: today 0.0182/4004, 0.0066/14703, 0.0198/3873; C-roll 0.0180/4037, 0.0067/14546, 0.0197/3897 (within 2.5 %); D-roll 3 C 0.0182/4003, 0.0066/14673, 0.0198/3872; D-roll 10 C and 6 C 0.0179/4078, 0.0079/12174, 0.0194/3993 (the middle zone moves by +20 % Kp and -17 % Ti).

Rows that get worse: **as-run default level, C-roll** (stored to refused, +80 min) and **D-roll 6 C** (same row, +62 min); **nominal cone 6 under D-roll 10 C** (+89 min, still stored); **one-zone nominal cone 6 under D-roll** (stored to quick, T_test 1212 instead of 1222 C, saveable: no). As-run default under noise draws (KILN_TUBE_NOISE 0.2 / 0.3 / 0.4; today: stored 14:13 / 14:14 / 13:35 h): C-roll gives stored 14:24 / refused 15:34 / stored 15:14 h; D-roll at 6 C refused in all three. So on this row the saving is 0 and the rule can move the row to refused, a seed-sized effect that I cannot separate from a real loss with three draws.

Closed loop after the autotune (cone error bottom / middle / top, `ok_summary_*.txt`): nominal cone 6 today -0.11 / -0.02 / -0.91; C-roll -0.07 / 0.00 / -0.88; D-roll -0.06 / +0.01 / -0.89; D-roll 3 C -0.13 / -0.05 / -0.94 (all within 0.35 cone; the top zone's -0.9 is that element's reach limit). The newly stored low rows fire at +0.25 / +0.22 / -0.17 (C-roll) and +0.26 / +0.21 / -0.16 (D-roll). The `high` bracket cannot reach cone 6 at all (-5.0 to -6.3 cone today) and moves by up to 0.27 cone (C-roll), 0.70 (D-roll 10 C), 0.11 (D-roll 3 C), which is the gain set it was fired with, not a degradation of a reachable firing.

### 3.2 one-zone nominal (`z1_*.txt`, thermocouple middle)

| level | today | C-roll | D-roll 10 C |
| --- | --- | --- | --- |
| default | settle 2.24 h, run 12:43 h, T_test 948 C, stored, Kp/Ti 0.0150/5267 | settle 0.48 h, run 11:04 h, T_test 954 C, stored, 0.0149/5305 | settle 0.16 h, run 10:31 h, T_test 951 C, stored, 0.0150/5258 |
| cone 6 | settle 0.67 h, run 14:32 h, 1222 C, stored | identical to today | run 13:44 h, T_test 1212 C, quick, saveable no (worse) |

### 3.3 stock e3q presets, 26 presets x 5 seeds (`e3q_*.csv`, `e3q_stats.txt`, `e3q_compare_*.txt`)

| rule | settle mean (min) | total run mean / best / worst (h) | T_test offset to today (C, min / max) | state changes | new closed-loop trips | kinds changed |
| --- | --- | --- | --- | --- | --- | --- |
| today | 38 | - | - | - | - | - |
| C-roll (35, recommended) | 15 | -0.31 / -2.60 / +1.33 | -5.8 / +5.2 | 0 | 0 | 5, all better |
| D-roll 10 C (36) | 8 | -0.55 / -3.69 / +1.19 | -9.6 / +5.5 | 0 | 0 | 5, all better |
| D-roll 6 C | 9 | -0.52 / -3.69 / +1.19 | -6.0 / +5.5 | 0 | 0 | 5, all better |
| D-roll 3 C | 14 | -0.40 / -2.95 / +1.19 | -3.0 / +2.9 | 0 | 0 | 5, all better |

By class, C-roll (settle mean today to candidate, run change mean): big / coupled / uneven / weak 37 to 13 min, -0.42 h; small kilns 49 to 26 min, -0.41 h; size_* 38 to 16 min, -0.32 h; hold_* 5 to 5 min, 0. K_i error against the plant truth: mean 0.0285 to 0.0271, worst 0.222 to 0.082 (the worst one is a refused row that is now measured); w_i worst 0.054 to 0.010. The five kind changes are `big_dead_time_x2` seeds 4 and 5, `size_3h_3z_b20` seed 5, `size_6h_3z` seeds 1 and 3, REFUSED or QUICK to FULL (QUICK for `size_6h_3z` seed 3 under C-roll).

Cone excess (E3y line per preset; worse = hi excess larger or lo shortfall more negative by more than 0.05): C-roll none; D-roll 10 C and 6 C: `big_dead_time_x2` hi excess +0.19 to +0.25, lo shortfall -0.05 to -0.14; D-roll 3 C: `big_dead_time_x2` +0.19 to +0.31. The seed spread of a preset (the same preset run with a differently timed dwell, i.e. the three D-roll variants and C-roll) is +0.19 to +0.31 for `big_dead_time_x2`, so a single move of 0.06 to 0.12 is inside what another noise draw gives; no value passes the 0.35 limit.

The gates of sim_at_e3q are NOT met unchanged by any rule: the new FAIL lines (`e3q_compare_*.txt`, against the same single-preset run of today) are the aux-on run-length check (`firmware/KilnFW/App/test/sim_autotune_e3q.c:1918`, 14 presets; the restart returns to SETTLE where the stationary rule can re-enter at once, not resolved), listed known-shift bounds (small_tau30_pwr0p7 over_excess 1.80 against 1.60, small_tau60_pwr0p7 e3y_settle_excess 6873 against 6622, small_tau60_pwr1p5 e3y_over_worst 1.10 against 0.89, big_dead_time_x2 e3y_over_worst), "exactly 1 fired runs Accept would refuse" on `big_dead_time_x2` and `size_3h_3z_b20` (the refused runs became FULL) and the pooled e3y over-excess. No bound was loosened; the change would need those pins re-ruled, as the CPHOLD candidate 7 did.

## 4. Guards (Q4)

Guard events counted in the ownerkiln rows ("guard trips during the autotune", ESP + Pico): 0 in every row of every candidate, except the as-run kiln without current sensors, which trips today in the climb before the settle (29 files of 224, identical in mode 0 and in each candidate; the only extra is mode 16 on high, sensors off, cone 6). In the e3q sweep every state is unchanged against today (0 changed runs of 130 for C-roll, D-roll 10 C, 6 C, 3 C) and no closed-loop trip is new. The rule only changes when the settle ends and what window the stop rule sees; the setpoint and PID are never touched, so guards 1, 2, 4, 5 and 8 see the same heater commands as today during the settle (the hold continues at the stated level).

Peak over T_test: unchanged in every row, because the overshoot happens in the climb; the largest peak is +7 C (nominal default 955 C against 948.5 C), identical to today. The stored level can sit above the stated level by up to 5.2 C (C-roll, e3q) and 6 C (one-zone default); it is the mean of the zones, not a higher setpoint.

## 5. The real kiln so far

`real_settle.csv`, arrival at 948.5 C at 06:24:15Z, 36 min of settle (data to 2151 s; errors against 948.5 C, 10 min slopes): 0 s -5.5 / -3.7 / -12.4 (top / middle / bottom); 636 s +3.0 / +3.3 / -6.4, slopes +40 / +30 / +29 C/h; 1271 s +5.7 / +3.2 / -4.5, slopes +12 / +7 / +13; 1908 s +6.7 / +5.1 / -2.8, slopes -27 / +0.4 / +6 C/h, duties 0.70 / 0.36 / 0.81. The TOP zone's reading (z0) jumps by up to +26 C (949 to 975 to 967 C at 2024 s) and this is not heat: from 317 s on (06:29:33Z, about 949 C) it drops by about 10 to 15 C within one 10 s sample when the top heater switches off and jumps up by up to about 20 C when it switches on, and both decay in 30 to 40 s. **Correction 2026-12-26 (TCNOISE_STUDY.md section 7):** these amplitudes and the decay are those of the LAG-COMPENSATED reading (`actual_c`, tube lag 60 s); the RAW reading the controller gets is a two-level offset: it steps by a median of 6.7 C (from 06:30Z), 4.0 / 4.1 C (07:00 and 07:30Z), 2.2 C (08:00Z) within one sample at the heater's edge and then stays flat. The compensation made the steps about 2.5 times larger and gave them the decay. A thermocouple in a protection tube cannot move that fast; the middle, bottom and safety readings stay within about 1 C. Up to 846 C switching the same heater moved the reading by less than 1 C. The cause is electrical and unproven (leakage through hot insulation, a thermocouple or lead near the element, a poor junction). The mean over a switching cycle looks usable; single samples and the slopes of the top zone in this section are not. After 36 min the top and middle are above T_test and the bottom is about 3 C below and rising. (The first version of this section named the top and bottom zones the wrong way round.) The real settle is not finished, so the real settle length and the stationary-entry time on the real kiln are NOT known; the log of that run continues and should be replayed against the recommended rule (`real_extract.py` then replay through `atset_settle` rules) when the dwell has started.

## 6. Recommendation

Optional, size M, saving 0 to 2 h per autotune depending on the kiln, none at the nominal kiln's cone 6 level: the rule above (stationary entry after 20 min, 10 C and 3 C/h, measured level stored and reported, rolling 90 min dwell window, 8 h elapsed limit). Reason it is not recommended outright: it does not shorten the physical convergence of the slowest zone's hold duty (about 4.4 h on the ownerkiln plant), the as-run row can become refused, the stored level is a measured one up to 6 C from the stated level (the owner's rule "the autotune tests at the stated level" is relaxed by that amount), and the e3q pins must be re-ruled. The dwell-from-arrival variant saves more but its offset (up to -9.6 C) and its cone 6 results are worse. Not recommended: integral correction (a), shared level move (b).

Patch text: `recommended_change.patch.txt` (hooks of the prototype in `prototype_hooks.patch`). Host tests it needs are listed in that file (new stationarity, entry, roll and negative tests; re-rule of test_autotune_engine_prestart, sim_at_m1, sim_at_e3q, sim_tube_study).

## 7. Files and reproduction

`docs/sim/data/atsettle/`: `prototype_hooks.patch` (prototype hooks; host build only, MSVC `_MSC_VER`), `recommended_change.patch.txt`, `atsettle_rows.py` + `run_ok_matrix.sh` (ownerkiln rows, 4 jobs), `atsettle_sweep.py` + `atsettle_parse.py` + `atsettle_compare.py` + `atsettle_stats.py` (e3q), `atsettle_table.py` + `atsettle_ok_summary.py` (ownerkiln tables), `q1_tail.py`, `real_extract.py`; results `ok_all.csv`, `ok_summary_*.txt`, `z1_*.txt`, `e3q_*.csv`, `e3q_compare_*.txt`, `e3q_stats.txt`, `q1_ownerkiln_tail.txt`, `real_settle.csv`. Reproduce: apply `prototype_hooks.patch` to a worktree, build with `build_host_tests.ps1 -OutDir <d> -Only 'sim_at_e3q|sim_tube_study|sim_realexec'`, then `KILN_ATSET_DWN=2880 python atsettle_rows.py <d> <out> 35 nom on` and `KILN_ATSET_DWN=2880 python atsettle_sweep.py <e3q exe> <out> r35d --mode 35`. Prototype mode names: 3 = c, 4 = d, 8 = a, 16 = b, 35 = C-roll, 36 = D-roll (OFF = `KILN_ATSET_OFF`), `d` = elapsed limit 2880.

Not done: capacity x1.5 and x2 owner_real rows (the earlier study's matrix), seeds on the ownerkiln plant (only three noise draws for one row), the aux-on interaction, the target build, the final replay of the real settle. Two of my sweeps overlapped for about two minutes and ran six simulation processes of mine at once (limit 4) before I stopped the older one by process id.

---

## Earlier study of 2026-12-21 (package atsettle, parked), kept as written

Record of a study on the long wait between the climb to the test temperature T_test and the 90 minute dwell. Host sim only, 2026-12-21, one seed per row, nothing on hardware. Result: the cause is understood, no candidate was good enough to land, the work is parked. The code that was built is kept at commit e3e196806, branch keep/atsettle-wip (not for landing); the harness and scripts of the study are at commit 80cacb8de on the same branch history.

Units: durations in hours (h), temperatures in C. "Cone units" are the cone-number offsets the closed-loop cone 6 firing reports (cone S); "peak S minus target" is the same firing in C. Phase 1 of this study printed the cone offsets with the unit C; they are cone units.

## Setup

The 18 owner_real rows: six plant variants (fitted, loss x1.3, loss x0.8, power x0.92, thermocouple bias 0.7, bias 1.0) times three bring-up variants (nominal, fast, slow). Plant heat capacity at x1 (the fit to the owner's cold trace, KILN_TUBE_CTOT 22000), x1.5 (33000) and x2 (44000). Natural runs: the 16 h cap and the checkpoint estimate stop were switched off so the total shows. Bootstrap gains that adapt, wizard settings only, T_test 910 C, 1300 C maximum, weak top zone, thermocouples in protection tubes. After each run a cone 6 firing (hold 10 min, 150 C/h) on the run's gains.

## What the settle is, on dev

The settle starts when the climb reaches T_test and every zone is held there; it ends when every zone's 5 minute mean reading has been within 1.5 C of T_test for 5 minutes (the dwell then counts from the start of that stretch). It is bounded by 4 h. Measured on dev:

| capacity | settle h, median / max | total run h, median / max | result kinds FULL / QUICK / partial / none | rows over 16 h |
|---|---|---|---|---|
| x1 | 0.48 / 3.07 | 10.0 / 12.1 | 18 / 0 / 0 / 0 | 0 |
| x1.5 | 2.56 / 3.67 | 13.1 / 15.3 | 17 / 0 / 1 / 0 | 0 |
| x2 | 3.09 / 3.96 | 16.1 / 18.3 | 9 / 0 / 9 / 0 | 10 |

It is bimodal: rows with the slow bring-up variant and the power rows settle in 0.2 to 0.5 h at x1; the other x1 rows take 2.2 to 3.1 h; at x1.5 and x2 nearly every row is long (2.4 to 4.0 h). Of 41 rows with a settle over 1 h, none differs in cause.

## Cause

After the climb, stored heat behind the tubes (walls and load) keeps arriving at the sensors after the heater has been reduced. Every zone overshoots T_test by 4.6 to 9.4 C, the peak coming 0.6 to 1.4 h into the settle (x2 and the bias rows are worst). The duty falls to the steady hold duty (0.27 to 0.37) and then sits there for 1 to 2 h while the readings cool back at 0.2 to 0.4 C per 10 minutes. The bootstrap PI's integral time is 3600 s before the module has measured otherwise, so a +4 C error is removed with a time constant of about an hour; that is the pace of the cool-back. The settle ends when the last zone drops under +1.5 C; the last zone out of band is always above the band (+1.4 to +2.4 C at the last 5 minute row, mostly the Bottom zone), never below, so nothing waits for a lagging zone and the ramp lock is not involved.

Example, x1 fit fast row (hours, reading C / duty, setpoint 910 C): 6.83 climb 886 / 0.91, 893 / 0.59, 893 / 0.74; 7.17 settle begins 911 / 0.46, 912 / 0.34, 910 / 0.46 (in band for 15 minutes, then out again); 7.50 917 / 0.33, 914 / 0.29, 914 / 0.38; 8.00 916 / 0.28, 914 / 0.28, 914 / 0.34; 9.17 912 / 0.28, 912 / 0.29, 912 / 0.34 (in band, dwell at about 9.5 h).

The climb itself: mean commanded duty over the climb 0.83 to 0.98 on the Bottom zone, 0.59 to 0.76 on the middle zone, 0.70 to 0.91 on the Top zone. The Bottom zone is at full duty from about half way (rail-limited), the other two are held to its pace by the ramp lock, and the commanded rate falls from 300 to 133 to 75 C/h through the Q4 backoff, the curve cap and the 150 C/h arrival cap. The achieved climb rate is 130 to 220 C/h at x1 and 77 to 117 C/h at x2. This is physics plus deliberate rate limiting, not unused power from a control fault.

## Candidates tried

Each was behind a sim-only switch, measured on the same 54 rows (settle median / max h, total median / max h, kinds FULL / QUICK / partial / none).

| candidate | x1 | x1.5 | x2 | verdict |
|---|---|---|---|---|
| dev | 0.48 / 3.07, 10.0 / 12.1, 18/0/0/0 | 2.56 / 3.67, 13.1 / 15.3, 17/0/1/0 | 3.09 / 3.96, 16.1 / 18.3, 9/0/9/0 | reference |
| in-band band 3 C | 0.31 / 0.45, 18 FULL | 1.78 / 2.93, 17/0/1/0 | 2.28 / 3.08, 9/0/9/0 | helps only where the cool-back is short; x1.5 and x2 still 2 to 3 h |
| band 3 C plus slope limit (rate criterion, 6 or 10 C/h) | settle 1.7 h median (longer than dev) | similar | 1.5 / 2.7, 3 rows lose FULL | slope stays over the limit; rejected |
| settle cap 90 min, dwell started anyway | 0.48 / 1.50 | 1.50 / 1.50, 18 FULL | 1.50 / 1.50, 9/0/9/0, total 15.8 / 16.9 | dwell starts while the kiln still cools; small gain |
| settle cap 60 min | 0.48 / 1.00 | 1.00 / 1.00, 18 FULL | 1.00 / 1.00, total 13.6 / 14.6, FULL 3 of 18 | loses FULL results at x2 (stationarity test refuses zones); rejected |
| slower arrival (60 C/h over the last 30 C, or 40 C/h over 40 C) | settle 2.2 to 2.4 h | 2.55 to 2.65 | 2.95 to 3.15 | the overshoot stays; settle not shorter; rejected |
| short integral time (300 s), whole settle, symmetric | 0.70 / 0.87, 18 FULL | 0.89 / 1.02, 18 FULL | 1.01 / 1.15, total 13.1 / 14.5, 9/0/8/1, 0 rows over 16 h | best on the owner rows; breaks e3q and m1 (below) |
| 600 s, or 300 s with band 3 C | 0.24 to 0.95 | 15 or 14 of 18 FULL at x1.5 | 8 FULL | loses FULL rows at x1.5 |
| 300 s from the start of the arrival (last 100 C) | 0.63 / 0.73 | 17 FULL, one row lost | 5 FULL | peak overshoot unchanged, so the overshoot is not integral built up in the climb; rejected |
| 300 s only while the reading is above the setpoint | 6 rows lose FULL (settle runs to the 4 h limit) | not run | not run | the integral falls fast above the setpoint and rises slowly below it: a biased integral that leaves the zones under the band; rejected |
| 300 s only while more than 1.5 C above the setpoint and only where the module's Ti is at its 3600 s ceiling (gated) | 0.41 / 2.03, 9.5 / 11.3 h total, 18 FULL | 0.86 / 1.58, 18 FULL | 1.12 / 1.65, total 14.5 h median, 0 rows over 16 h, 7 rows with gains on all zones (dev 9) | owner rows fine; breaks e3q and m1 (below) |

The overshoot itself was not changed by any of them: its peak (median / max over 18 rows, C) is 5.5 / 6.6 at x2 with the short integral time against 6.2 / 9.4 on dev. What the short integral time changes is how fast the duty falls while the reading cools back.

Quality of gains on the rows that finish (cone 6 firing, dev against the symmetric short integral time): worst-zone cone offset 4.21 / 3.94 / 3.47 cone units at x1 / x1.5 / x2 in both, every maximum being the loss 1.3 slow row that trips guard 1 (50 to 64 trips) in both; peak S minus target, maximum over rows 23.6 / 23.8 / 24.0 C in both, median 6.2 / 4.1 / 3.2 C on dev and 6.5 / 4.05 / 3.4 C with the short time; no row moves by more than 0.5 C.

## The bias 0.7 nominal row at x2

On dev the Bottom and middle zones are FULL and the Top zone is refused; with the short integral time all three are refused. The refusal is the over-fire bound (result flag 0x20, kind 4, "gains failed the over-fire bounds, withheld"), not a failed relay: the run ends with "relay measured: four settled cycles" in both. The identified Bottom-zone K moves from 2408 to 2468 C (time constant 60531 to 62057 s) because the dwell is a different one (5400 s against 7200 s on dev), and on the bias rows the bounds sit next to these numbers. FULL and partial swap in both directions across the matrix for the same reason (at x2 three rows lose FULL and three gain it; rows with a refused zone are 10 of 54 on dev and 9 of 54 with the short time): an identification at a bound edge changes sides when its inputs move by 2 to 3 percent.

## Why the build was stopped

The short integral time was built on the real executor path (a flag in the bootstrap run state, one shared gain routine used by the executor and the sim, the engine asking per sample and releasing on every ending, unit tests and sim pins). The default host simulations then regressed:

| variant | sim_at_e3q (default run) | sim_at_m1 (default run) |
|---|---|---|
| symmetric, whole settle | bring-up guard 1 aborts: big_top_loss_x1p5 4 of 5 runs, small_tau30_pwr0p7 4, asym_unc_power70 3, big_underpowered_top 3, big_uneven_power70 2; more than 40 unlisted shifts (dwell_short, gated_short, K_i, over_excess) | 18 checks fail |
| gated (above 1.5 C, Ti at ceiling) | still 1 to 3 of 5 guard 1 aborts on big_underpowered_top, big_top_loss_x1p5 and asym_unc_toploss; unlisted shifts on 9 presets; known-shift bounds exceeded | 48 checks fail (perturbed-L presets, hold-limited top x0.74) |

With the override off the default sim_at_m1 passes 5384 of 5384 checks. The presets overshoot after the climb as the owner rows do (68 of 205 m1 runs peak over 5 C in the settle; 70 of 205 settle for over 1 h), so no gate on overshoot size or settle length separates them from the owner kiln. The aborts end an autotune that dev completes; the presets with the weak Top zone are the owner kiln's class. The guard 1 aborts are not visible on the owner_real rows (one seed).

## Ideas not tested

1. The short integral time together with a duty floor at the checkpoint hold duty (from the checkpoint hold-duty curve), so the faster integral cannot take a zone below what it needs to hold and then trip guard 1 on the way back into the band. To be judged on the full e3q sweep (25 presets x 5 seeds), not only the owner rows.
2. Moving the test setpoint to where the zones settle instead of waiting for them to come down (the dwell would be measured at the temperature the kiln reaches rather than at 910 C, and the dwell would start earlier).
3. A hold-now target below T_test by the predicted overshoot (stop heating earlier); the overshoot is stored heat, so this is a root fix, not measured.

## Not run

Capacity x3; more than one seed; cones other than 6; e3q and stock presets for the candidates other than the two override variants above; the target build; hardware.
