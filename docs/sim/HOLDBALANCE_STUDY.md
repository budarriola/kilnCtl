# HOLDBALANCE: the peak hold ends where over and under are equal (2026-12-31)

Host simulation only (`sim_realexec`, real executor), not kiln-verified. Owner answer 2026-12-31 to the ARRGATE rule: "Under firing is just as bad as over firing."
Data and runner: `docs/sim/data/holdbalance/` (`hb_run.py --set hb2|hbe`, `cmp.py`, `base_*.csv` = origin/dev cd99ce136, `new_*.csv` = this change).

## 1. What changed
The ARRGATE median end (`hh_heat_end(median)`, `profile_executor_ramp_assist.c`) ended the hold when the median zone had the plan's heat work AND (the hottest zone's error was at least the coldest zone's miss, OR the hottest was +0.30 cone over). The second clause is the old lead cap: with a laggard further than 0.30 cone short it ended the hold at +0.30 on the hot zones and left the laggard far short.
Now the second clause only applies when the coldest driving zone no longer gains heat work (`settle_stalled`, or it has no heat work at all). Otherwise the hold ends when the mean of the hottest and the coldest zone's error (in cones, from the heat work to the end of the hold, as before) reaches zero: over and under equal. Floor (75 percent of the programmed hold from the median's arrival), the +0.20 over bound, the budget end, dead / following / ride-through zones and one-zone kilns are as before (a one-zone kiln has hi = lo, so the test is the old one).

## 2. Measurement (step 1 and gate)
189 rows per build (hb2: plants nom_L, nom_B, ok3_L, ok3_B, small, large, tube, nom1_B, ok3_1z_L; cones 6 and 10 x hold 10, 30, 60 x power 0.85, 1.0, 1.1; cone 04 power 1.0) and 105 event rows (hbe: nom_L, ok3_B, large x cone 6 hold 10/30/60, cone 10 hold 30, cone 04 hold 30 x weak zone 0.6, weak 0.9, well-insulated hot zone, lost thermocouple, slipped thermocouple 1.5 C/min, pause in the hold, dead element).
| | rows | same | better (largest abs error) | worse | new fault | longer and worse |
|---|---|---|---|---|---|---|
| healthy | 188 | 183 | 5 | 0 | 0 | 0 |
| events | 105 | 93 | 6 | 0 | 0 | 0 |
Faults / unfinished rows: healthy 1 / 2 both builds; events 26 / 26 both builds (dead element, slip, weak 0.6 rows end in guard trips or finish short in both).
Rows that changed (zones bottom / middle / top in cone, hold end in h):
- nom_L cone 10 hold 60 power 0.85: dev +0.28/-0.60/+0.01 (15.86 h) -> +0.43/-0.46/+0.16 (15.96 h); power 1.0: +0.28/-0.54/+0.05 (16.11 h) -> +0.40/-0.42/+0.16 (16.20 h).
- nom_L cone 10 hold 30 power 0.85: +0.29/-0.47/-0.01 -> +0.37/-0.40/+0.07; power 1.0: +0.28/-0.41/+0.08 -> +0.34/-0.35/+0.14. cone 6 hold 60: -0.35 -> -0.34.
- events (nom_L): lost thermocouple cone 10 hold 30 +0.29/-0.46 -> +0.37/-0.39 (working zones); weak 0.9 cone 10 +0.28/-0.41 -> +0.34/-0.35; cone 6 hold 60 lost TC +0.28/-0.42 -> +0.33/-0.36.
Largest absolute error of the matrix: unchanged (set by rows this rule does not touch, ASSIST-RESIDUE); largest of the changed rows 0.60 -> 0.46. No row more than 0.05 worse in largest absolute error; the hold is longer by at most 0.10 h (under the stretch cap, same budget end).
Only nom_L with a model at cone 10 changes: the other plants end on the first clause before the +0.30 lead is reached, or their laggard is stalled (flat) and keeps the cap.

## 3. Not done (one pass, owner's coordinator 2026-12-31)
- The "best possible end time from the recorded heat work" per row was not computed (no per-zone heat work in the run output); the table above compares the rule against today's end only.
- Rows not run: the full 14-plant x power matrix of step 1 (trimmed to 9 plants, cone 04 power 1.0 only, hbe 3 plants), weak zone 0.6 only on the hbe plants, no plants "not fitted to" beyond tube, small, large.
- The finish text names zones 0.35 cone short or more as before; no new text.
- No second candidate was needed.

## 4. Checks
Prestart executable: the slow-laggard case (laggard 28 C under the peak climbing 0.36 C/min): the hold ends at 980 s where the old rule ended at 920 s (`test_arrgate_wait_counts_as_hold`, pinned 960 to 1000 s). negtest (`tools/negtest.ps1`, prestart executable): the old lead cap restored is CAUGHT by the new test. Dropping the stalled-laggard relief is MISSED: in the unit simulation a flat laggard 50 and 100 C short still reaches hi = -lo (1347 s, 1609 s) before the +0.30 lead, and no simulated row differs either, so that branch is defensive and untested (known limit, KNOWN_ISSUES).
Target build OK, `.dram0.data` 0x6132 = 24882 B (ceiling 25000), `check_executor_task_stack_budget.ps1` OK (exit 0), sim_realexec self-check passed (3 host executables built and passed).
