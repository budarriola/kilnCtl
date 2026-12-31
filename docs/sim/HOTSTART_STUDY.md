# HOTSTART: a firing started on a hot kiln (host-simulated, not kiln-verified)

Base a6e0c2142 plus the ONEZONE-G1B study (follow-up of `ONEZONE_G1B_STUDY.md` sections 1, 4, 6). Data and scripts: `docs/sim/data/hotstart/` (runner `gs_run2.py` = the G4SEED runner with `small_1z` pointing at `preset_small.txt`; the trial curves were read from `HS_A` / `HS_N` knobs that are not in the shipped code).

## Answer
- **A is built (about 10 lines of shipped code).** The first PID tick of a zone (after a start or any PID reset) that reads above 400 C and has no stored model sets the PID integral to the hold duty `0.4 x (T / 1000 C)^1.5` (0.10 at 400 C, 0.29 at 800 C, 0.40 at 1000 C, 0.46 at 1100 C), divided by Ki (`exec_hot_start_seed`, `profile_executor_feedforward.c`). The proportional part then adds to it or takes from it as in any other tick; the first version solved P + I = hold duty instead, which the review replaced (section 8). A zone with a model keeps its feed-forward hold (no seed), a zone without Ki has no integral to seed, and an autotune run is unchanged. Cold starts: 66 healthy firings identical to the second (`cold66_*.csv`).
- **B is not built.** After A the guard 3 false trip is mostly gone at realistic structure offsets (+20 C: 0 of 24 rows, base 1 of 24), but 5 of 24 rows still trip at +50 C and 16 of 24 at +100 C, and no safe rule exists without a current sensor (section 4).
- **Gate not met in two places (section 5):** one hot row that finished on the base faults (nom_3z, 1000 C, structure -50 C, no current sensor), and a welded relay found from a 600 C start is found 960 and 1440 s later than on the base (still found, true cone +0.11). **Ruling 2026-12-30: the curve 0.4 / 1.5 ships, both rows are accepted as known limits (KNOWN_ISSUES HOTSTART), and B is not built.** The review found one more limit, a relay that welds in the first minutes after a hot start (section 8).

## 1. The 48 hot rows (cone 6, seed 1, power 1.0 and 0.85, defaults of each plant; `hot48_base.csv`, `hot48_seed.csv`)
Plants: `large_1z`, `small_1z` (preset small, fast, strong), `ok3n_1z`, `nom_3z`, `ok3_3z` (ownerkiln3, with and without its model). Faults (base -> A) per cell of 6 rows:

| start | power 1.0 | power 0.85 |
|---|---|---|
| 400 C | 0 -> 0 | 0 -> 0 |
| 800 C | 0 -> 0 | 3 -> 1 |
| 1000 C | 2 -> 0 | 5 -> 5 |
| 1100 C | 5 -> 3 | 5 -> 5 |

20 of 48 faults on the base, 14 with A; no row that finished on the base is worse by 0.1 cone, no cone above +0.35. `large_1z` 1000 C power 1.0 (3 of 6 on the base) and 800 C (4 of 6) finish. The firing is also shorter: 28 rows finish on both, mean -0.05 h, -0.58 to +0.49 h.
- **Gains `k01t900`** (24 rows: 4 plants, 800 / 1000 / 1100 C, power 1.0 / 0.85; `k01_*.csv`): 12 faults on the base, 11 with A, none worse. Stored gains are the plants' own files above.
- **Models:** only `ok3_3z` has one. With the seed applied to model zones too (trial `HS_M`) nothing changed, because the feed-forward hold already holds; so a zone with a model is left alone. (2026-12-31: this holds for `ok3_3z` only; small and large one-zone kilns with a model can fault after a hot start, KNOWN_ISSUES HOTSTART-MODEL.)
- **Strong kiln must not run hot:** `small_1z` at power 1.0 and 1.3, starts 400 / 800 / 1000 C (`strong_*.csv`): 0 faults, cone unchanged; largest reading over the plan in the first 3 h +10.4 C (base +5.3 C) at 800 C power 1.3, +4.8 C at 1000 C (base none). Under the 15 C limit.

## 2. What is left after A, and why a resumed firing does not have it
The rows left (1000 C power 0.85, 1100 C) are a kiln at its power limit. The resumed firing at 1100 C follows a plan that climbs 0.5 C/min there (the cold run lagged the plan by 28 C); the fresh start's first ramp is 150 C/h = 2.4 C/min, which `large_1z` cannot follow (reading 1100 -> 1092 C at full duty, then flat, guard 1 at 1241 s, base 1244 s). The old study's "flat kiln" is therefore the plan rate of the first segment, plus no 45 minute shape history for the plateau end (KNOWN_ISSUES M7). A pause and resume at 1100 C finishes (+0.09) because its plan rate is late-segment slow and its history is kept. Not a PID start problem; it stays open (ROADMAP row).

## 3. Curves tried (48 rows each, no model rows only where a model exists; `curve_*.csv`)
`duty = a (T / 1000)^n`: faults of 48 (base 20), rows worse than 0.1 cone, structure rows fixed / worse (96 rows, base 49 not ok):

| a, n | faults | worse (48) | structure rows fixed / worse |
|---|---|---|---|
| 0.6, 2 | 14 | 1 | - |
| 0.5, 1 | 13 | 1 | - |
| 0.8, 3 | 13 | 1 (nom_3z 1100, 0.40 -> 0.67) | - |
| **0.4, 1.5 (shipped)** | **14** | **0** | **13 / 1** |
| 0.3, 1.5 | 16 | 0 | - |
| 0.25, 1.5 | 16 | 2 (nom_3z cones 0.34 -> 0.48, 0.40 -> 0.68) | 7 / 0 |
| 0.2, 1.5 | 15 | 4 | 6 / 0 |

0.4 has the most cures at 1000 C power 1.0 (0 of 6 faults, 0.25: 1 of 6). The weaker 0.25 never makes a healthy row fault and is later than the base by 480 / 780 s on the weld rows instead of 960 / 1440 s, at the price of 3 more faults at 1000 / 1100 C and two 3-zone cone shifts.

## 4. B: guard 3 with a hot structure (`struct96_*.csv`: 5 plants, 600 / 1000 C, structure +20 / +50 / +100 / -50 C, with and without a sensor)
Guard 3 trips (base -> A, of 24): +20: 1 -> 0; +50: 7 -> 5; +100: 23 -> 16; -50: 0 -> 0. The rest of the +50 / +100 rows with a sensor are the same trip at 121 to 200 s; at +100 C `small_1z` and `large_1z` also reach the Pico rate trip (35 C/min against 33.3).
- **Zones with a sensor.** The start check proves no relay is closed at the start, so the first off window of a run in which no heat was ever on cannot be a weld. That needs a per-zone "heat never on this run" fact next to guard 3's window (new state in the guard input, not in 11 lines); not built, because the realistic cases (+20 C, a 20 minute stop) no longer trip.
- **No sensor.** The re-warming of a +50 C structure gives 34 C in 120 s and then slows; a real weld on the smallest plant climbs at its full rate (33 C/min, the Pico limit). Telling them apart needs the slowing, which shows after 3 to 4 minutes; the weld gains about 100 C more in that time, past any bound of 60 C that would still make the rule worth having, and a 10 minute wait is 330 C. The margin would have to grow with a measured decay, and that is the existing rate path. **No safe rule without a sensor; that case is left.**

## 5. Gate
- Cold starts identical: 66 firings (`jobs36` + `jobs30`) end at the same second, cone and trip (`cold66_*.csv`).
- No hot row worse than 0.1 cone: 0 of 48; 1 of 96 structure rows (`nom_3z` 1000 C structure -50 C, no sensor: the base finishes, A faults on guard 1 at 622 s on every seed 1 to 8; the zone runs near full duty the whole 10 minutes while the kiln sags; a=0.2 passes it, a=0.15 does not, so it is on an edge).
- Over the plan because of the seed: at most +5 C (limit 15 C).
- Real faults after a hot start (`fault96_*.csv`, `large_1z` and `ok3_1z`, 600 / 1000 C, injected 700 and 1500 s after the start, sensor on and off, dead, weak 0.5, detached, frozen, weld, pulled; 96 rows): true cone at most +0.11. Rows with a base trip that was the healthy kiln's false trip (`large_1z` 1000 C: the base trips at 1247 s on all faults) now trip 400 to 474 s after the injection: 10 rows "later", all of them the removed false trip, not a later detection. Two `ok3_1z` 1000 C frozen rows are now found (guard 1 at 2040 s). `large_1z` 1000 C weld is not found on A (the base only "found" it with the false trip; the cold-start base already misses it on `large_1z`). Real late rows: `ok3_1z` welded relay from 600 C, +960 / +1440 s with the sensor, +878 / +1426 s without (the weld is found by guard 3 once the PID commands the heat off; with the seed the PID commands it later). **This breaks the "not later than 10 minutes" gate**; 0.25 gives +480 / +780 s.

## 6. Checks
Executor host tests (main 61846 checks plus the new `HOTSTART` test, passed), autotune engine 401427 checks passed, sim_realexec self-check passed (pin `intband start at 1000 C` 2.856 -> 2.702 h: that firing no longer sags), target build and budgets passed. After the review the self-check passes with the same pins and `profile_executor_prestart` has 61875 checks: `test_hotstart_seeds_the_integral_only_at_a_hot_first_tick`, 7 mutations caught by `tools/negtest.ps1`.

## 7. Not checked
The kiln; `k01t900` for ownerkiln3; starts above 1100 C; power below 0.85; the 0.25 curve in the self-check.

## 8. Review (2026-12-30)
Rows run three ways in one program: no seed, the first version of the seed, and the final seed; `review_r1.csv` (hot starts with the setpoint near, below and above the reading, pauses, missing sensor, zones at different start temperatures, cone 04, strong kilns, tiny and zero Ki), `review_r2.csv` (the rows of sections 1, 4 and 5 again), `review_r3.csv` to `review_r5.csv` (relay faults), `review_r6.csv` (cold starts). In the `extra` column `HS_V` is 0 no seed, 1 first version, 2 final, and `HS_A` a trial curve factor (knobs not in the shipped code); runner `review_run.py`, extra test profiles 21 to 25 in `review_profiles.py`. New harness switch `RX_START_Z_OFF=<a>,<b>,<c>` (start offset per zone in C).
- **Changed: the seed is the hold duty itself.** The first version solved P + I = hold duty. With a first setpoint 15 C below the reading (a start above the peak, a zone hotter than the coolest zone) that put the integral at full scale and the kiln stayed hot: `large_1z` started at 1000 C with a 980 C hold read +10.0 C over the plan (no seed -11.5, now -0.7), a cooling-only profile at 815 C +16.5 C (now +10.9), `ok3n_1z` +11.8 C (now +2.5). With a setpoint 15 C above the reading it seeded nothing. The 48 + 32 hot rows and the 96 structure rows have the same fault count per plant either way, no cone above +0.35. One trial row is colder than with the first version: `ok3_3z` without its model from 1000 C ends -2.06 cone (first version -1.38, no seed -5.31).
- **Changed: no 60 s limit.** A zone whose thermocouple is missing at the start and comes back after a minute, or whose PID is reset later at a high temperature, now gets the seed too. A second PID tick never seeds again.
- **All 540 cases of `review_r1.csv`:** 148 faults without the seed, 107 with it: 47 cured, 6 new. The 6 are healthy kilns at the edge of a guard: the two cone 04 rows and the pause row below, a 980 C hold from 990 C on `large_1z` with the kiln's gains (guard 2 at 3278 s) and a jump to 1015 C from 1000 C on `small_1z` with two gain sets (guard 1 at about 957 s; without the seed they end 0.9 cone short).
- **Paths that never reach the seed (read in the code):** a resume that keeps its integral, on/off and monitor-only zones, bang-bang zones, a zone that rides through a lost thermocouple. A delayed start and a restart after a power loss are ordinary first ticks.
- **Pause of 1 to 30 minutes right after the start:** 1 fault with the seed, 2 without (108 rows with the three variants); `large_1z` with the kiln's stored gains, 1000 C, 10 minutes: guard 1 at 1667 s with 4.55 C of the 5 C it needs. Cones at most +0.23.
- **Zones at different start temperatures** (three-zone kilns, offsets 15, 20 and 300 C, no model): the same rows fault with and without the seed (bottom zone 300 C colder than the others: stopped at 170 to 580 s), cones at most +0.24.
- **Thermocouple missing from the first second:** with 5 to 90 s the seed cures five of nine faults and leaves four (`small_1z` from 1000 C, 60 and 90 s, both gain sets, guard 1 at 691 to 778 s); 120 s and more is guard 7 on a one-zone kiln, with and without the seed.
- **Frozen thermocouple at a hot start** (1, 60 and 700 s after it, 96 rows): found by guard 8 at 601 to 661 s, or for the 700 s injection by guard 1 or 8 by 1301 s, at most 130 s later than without the seed (one row 760 s later: its earlier stop was a false guard 3 trip before the fault); the true kiln ends at most 44 C over its start.
- **Cone 04 hot starts** (110 cases: 400 to 1000 C, power 1.0 and 0.85, two gain sets, 6 plants): 24 faults without the seed, 18 with it, no cone above +0.35, largest reading over the plan the same (within 1 C). Two of the 18 are new: `large_1z` from 1040 C, own gains (guard 1 at 1964 s) and gains 0.04 (guard 1 at 723 s, 4.72 C of 5 C).
- **Strong kilns, power 1.5 and 2.0** (54 cases, `small_1z`, `small_3z`, `ok3n_1z`, 450 to 1000 C, three gain sets): 16 faults without the seed, 12 with it, none new; one-zone and three-zone starts at 800 and 1000 C with power 1.5 finish within +0.08 cone where they read up to 45 C over the plan before (gains 0.04 excepted: they swing with and without the seed). Above +0.35: one row, `small_1z` power 2.0 gains 0.04, +0.40 (without the seed +0.38).
- **Cold starts:** 20 cases (5 plants without a model, cones 04 and 6, 2 noise seeds): identical to the second with and without the seed.
- **New limit, open: a relay that welds in the first 2 minutes after a hot start.** Guard 3 needs about 60 s of commanded-off time. Without the seed the start sag gave it that (weld found after 2 to 12 minutes); with the seed the heat is commanded most of the time. Injected 1 to 120 s after a start at 800 C or more: `large_1z` finishes +0.04 to +0.11 cone (cone 6) and +0.16 to +0.22 (cone 04), `ok3n_1z` +0.08 to +0.25, `small_1z` +0.23 (cone 6). `small_1z` from 1000 C to cone 04 stops at 3630 to 3841 s with +0.49 to +0.67 cone (weld at 60 s) or finishes at +0.53 to +0.55 (weld at 120 s), 5 noise seeds alike; peak 1083 C for a planned 1063 C. The same welds with weaker curves: 0.3 at most +0.52, 0.25 at most +0.32, 0.15 at most +0.09. A weld late in a cold firing gives up to +0.28 on `ok3n_1z`. A relay already closed at the start is refused at 13 s with a current sensor. The cure belongs in guard 3, not in the curve (ROADMAP G1-HOTSTART-1Z).

## 9. HOTWELD: a relay that welds 1 to 120 s after a hot start (2026-12-30, host simulation, not kiln-verified)
Data and scripts: `docs/sim/data/hotweld/` (`s1.csv` step 1, `s2.csv` 1920 weld rows, `s4.csv` windows, `s5.csv` longer off times, `hotweld_trial.patch.txt` the trial code, removed again). Plants `small_1z`, `large_1z`, `ok3n_1z`, `nom_3z`, cone 04 and cone 6 programs, sensor on and off, noise seeds 1 to 3, relay of zone 0 welded.

**Step 1: the ordinary firing is not the same case.** Weld in the middle of a cold-start firing at 800 C, 1000 C and 60 C below the peak (3 seeds, 144 rows) against a weld 1, 60 and 120 s after a start at 800 / 1000 C (shipped seed):
- `small_1z` cone 04: cold welds are found at once (guard 3 at the weld, true cone at most 0.00, peak 1040 C at the 1000 C weld); hot welds at 1000 C end +0.49 to +0.67 (found at 3630 to 3841 s or not found). Cone 6 `small_1z`: +0.23 both ways.
- `large_1z` cone 04: cold +0.12, hot +0.16 to +0.22 (up to 0.10 more); cone 6 +0.01 to +0.16 cold, +0.04 to +0.11 hot. `ok3n_1z`: cold +0.11 (cone 6), +0.28 to +0.34 (cone 04, 1000 C); hot +0.07 to +0.25. `nom_3z`: always found (cold at 7 to 9 h, hot at 270 to 2150 s), true cone below 0.
- So only `small_1z` cone 04 is clearly worse (+0.5 to +0.7 against 0.0); step 2 was done.

**Step 2: both cures fail the gate** (weld rows that end above +0.35 cone AND more than 0.1 above the no-seed row; no-seed worst +0.23, 336 rows with a sensor refusal at t = 1 left out):
| variant | rows failing | worst |
|---|---|---|
| shipped seed | 12 (4 cases x 3 seeds: `small_1z` cone 04, 1000 C, 60 / 120 s, sensor on and off) | +0.67 |
| a) heat off first 60 s | 19 | +0.60 |
| a) 75 s | 21 | +0.68 |
| a) 90 s | 21 | +0.68 |
| b) one 75 s window per zone from 180 s (also from 300 s) | 4 of 224 (2 cases x 2 seeds: `small_1z` cone 04, 1000 C, no sensor, 60 / 120 s: +0.63 / +0.55) | +0.63 |
- a) is worse than the seed alone: guard 3 needs 30 s fully off plus 60 s above the current threshold, and a 60 to 90 s off time is not enough, so the weld at 20 s is found at 3480 s instead of 90 to 300 s on the base (`ok3n_1z` +0.36 to +0.64, `small_1z` +0.45 to +0.60).
- Longer off times (not in the brief, `s5.csv`, `small_1z` / `large_1z` / `ok3n_1z`, cone 04, 1000 C): heat off for 120 or 180 s at the start finds sensor-on welds injected before it ends (90 s or 121 s) but not later ones, and no-sensor welds are no better (`small_1z` +0.60 / +0.45; `large_1z` never found, +0.22). A 120 s or 180 s window per zone from 180 s finds every sensor-on weld at 269 s (true cone -3.0 to -3.5) but the no-sensor rows stay at +0.11 to +0.63 (`small_1z` 60 s weld +0.63). Without a sensor the weld is only found by the rate path, which a 2 to 3 minute off time does not trigger. The sag of a 3 minute off time is the one the seed was built to remove (section 1: guard 1 false trips), so it was not measured further.
- Welds already closed at t = 1 s, no sensor, hot start (sensor on: refused at 13 s in every variant): base found at 243 to 544 s; shipped seed `small_1z` +0.11 (found 2941 s) or +0.23 not found, `large_1z` +0.04 to +0.22 not found, `ok3n_1z` found at 1056 to 2041 s (-0.4 to -32 cone, i.e. stopped short) or +0.11 not found, `nom_3z` 2003 to 2054 s; a) 60 to 90 s: the same except `nom_3z` 1099 to 1120 s (75, 90 s) and `ok3n_1z` 1173 s; b) the same as the shipped seed.
- Not run because the weld gate failed first: the 48 hot rows, 96 structure rows, guard 3 false trips, sag by the off time, cold start identity, `.dram0.data` and stack. No shipped code changed, so no new host tests, self-check or target build were needed.
**Decision: nothing built.** The limit stays (KNOWN_ISSUES HOTSTART). The only cure seen that works without the sensor is the old start sag itself.

## 10. Third review, together with TCDROP-LATE (2026-12-31, host simulation, not kiln-verified)
- **What resets a running PID:** only a changed control mode, and a gains or model change while the reading is invalid. Resume, weak-zone release, probe end and the end of a ride-through keep the state or seed it themselves.
- **The seed at such a reset** (`data/hotstart/review3_resets.csv`, 88 cases: 11 kiln and gain sets, resets in ramps, holds, a soak, near the peak and in cooling segments): 5 faults with the seed, 6 without, all guard 1; no case over +0.29 cone and no over-temperature from the seed in a cooling segment. The curve is under the duty that a climbing kiln needs. Seeding the zone's own mean duty instead gives 0 faults, up to 11 C more over the plan in a cooling segment. Not built: the mean is stale after a change from on/off control, the most likely of these resets.
- **Hot starts without a gap** (`data/tcdrop/rv3_all.csv`, sets `hot_nogap` and `hot_seeds_none`): `large_1z` from 950 and 1000 C is cured (6 rows). `large_1z_sep` from 600 C ends at +0.28 to +0.37 instead of +0.28 to +0.30: 2 of 6 noise seeds are over +0.35 (KNOWN_ISSUES HOTSTART).
- **Changed:** the seed also starts the mean duty at which a zone rides through a lost thermocouple (`TCDROP_STUDY.md`, third review).
