# G3EARLY2: guard 3 stops a healthy three-zone kiln without current sensors and without a model, 16 to 24 minutes after the start

Host simulation only (`sim_realexec`, plant ownerkiln3 / ownerkiln2 / size_6h, base cdbdd6190). Nothing was run on a board or the kiln. Not kiln-verified.

## 1. Is it the harness? No
The rows of `data/g4worn/review_rows.csv` (`RX_NOCT=1`, gains `B`, cone 10 / 04 programs, power 0.9 to 1.0) carry a weld that is scheduled for t = 25 200 s and later. Rerun with no fault switch at all (`RX_NOCT=1 RX_PWR_X=1.0 RX_SEED=5`, gains `B`, profile cone 10 hold 10): the same trip at 1420 s. The fault is never injected before the trip.

## 2. The trace (ok3_3z, gains B, no model: `k 0`, 100 percent, start 23 C, plan 80 C/h)
- The middle zone is driven at relay duty 1.0 from 420 s to 900 s (the reading lags the node: reading 26 C while the true node is 42 C at 480 s). Its heat goes off at about 940 s. Plan then 44 C; reading 45.3 C; true node 85 C.
- The reading keeps climbing, 3.0 C/min, because the tube catches up with the node (node 91 C at 1200 s). At 1420 s: rise 29.2 C in 480 s, plan allowance 10.7 C, margin 20 C, rate 3.04 C/min; neighbours driven at only 0.2 mean (under the 0.3 coupling threshold), no model (full-power rate 0), no current sensor. Guard 3 trips on the RATE path ("rate 3.04 C/min"); the margin path alone would hold until 40 C.
- Mechanism: with a model a zone has the neighbour-heat allowance (G3OWNRES) and the model allowance; a one-zone kiln has the cold catch-up excuse (G3CATCH). A multi-zone zone WITHOUT a model has neither, so the whole tube lag counts as a weld.

## 3. Healthy sweep (no current sensors, 4 workers, first 2 h of each firing, `data` not committed: scratch only)
540 rows: plants ok3_3z, own2_3z, ok_3z, large_3z, ok3_1z, own2_1z, large_1z; gains L, Ln, B, L_oz, B_oz, preset_large; programs cone 04 / 6 / 10 plus 60, 150 and 250 C/h first ramps with and without a 120 C candling hold; power 0.85 and 1.0; start 20 and 100 C.
Guard 3 faults in a healthy firing: base 32 of 540 (all `ok3_3z` and `ok3_1z`, 30 of them gains B without a model, 2 of them L/Ln with a model on a 250 C/h ramp), first trip 940 to 7153 s.
The noise, thermocouple lag, power 0.8 / 0.9 and start 60 C parts of the requested grid were NOT run (see section 6).

## 4. Fixes tried and the weld gate (scripts and tables: `data/g3early2/`, extra profiles 200 to 205 are `RXPROF` lines `60/150/250 C/h` first ramp, with and without `120 3600` candle, peak 1221 C)
The idea: give a multi-zone zone without a model the one-zone cold catch-up excuse (G3CATCH: extra 20 C on the margin, and the rate path stands down inside it, because the trip is a rate trip, not a margin trip).
- Variant 1 (any reading under 200 C at heat-off): healthy faults 32 -> 9 of 540 rows (`baseA.csv`, `newA2.csv`). Weld gate FAILED: of 105 weld rows (gains L and B, three plants, each zone, weld at the start, 100, 300 C, ...; `weldAB.csv`) 6 change, all gains B with the weld at 100 C: `own2_3z/B/100` and `/110` zone 1 end finished instead of tripping (guard 3 does not see that weld at all), `ok3_3z/B/110` zones 1 and 2 trip 282 s and 240 s later (true 178/201/177 -> 187/212/186 C and 115/123/155 -> 117/128/167 C), `own2_3z/B/100` and `/110` zone 2 are caught by guard 4 at 250 to 289 C instead of guard 3 at 184 to 222 C.
- Variant 2 (only a reading under 60 C at heat-off, the first heat-up from ambient): weld gate clean on 21 pairs (`weld3.csv`: gains B, start / 100 / 300 C points; 600, 1000 and peak - 30 C not run, they cannot differ by construction), healthy faults 32 -> 24 (`newA3.csv`). But it is no fix: the same kiln then faults at its NEXT heat-off window, with the reading over 60 C: e.g. ok3_3z gains B cone 10 100 percent, start 18 C, seed 5: 1420 s becomes 3520 s (rise 22 C, rate 2.38 C/min, true node 127 / 124 / 111 C); start 18 C seed 1 faults at 1360 s (not excused, no decaying shape) and start 20 C at 5080 s. The `sim_realexec` self-check row written for it failed (fault at 3520 s), which is how this was found.
Decision: no firmware change. A weld at 100 C reading and a healthy catch-up look the same to guard 3 on a zone without a model (same rate 2.4 to 3 C/min, same flat shape); an excuse wide enough to cover the healthy firings loses welds, an excuse narrow enough to keep them only delays the fault. This agrees with the G3COAST / G3PULSE rulings. The change was committed and reverted in the same branch.

## 5. What the owner can choose (numbers above)
1. Leave it: a healthy kiln with the stored default gains, no model and no current sensors can be stopped by guard 3 after 16 to 60 minutes (24 to 32 of 540 swept rows). Tell the user: run the autotune (a zone with a model has the neighbour allowances) or fit current sensors. Rows with a model also fault in 6 of 540 cases (250 C/h first ramp only).
2. Accept variant 1: 23 of 32 fixed, up to 6 weld rows (weld at 100 C, no model, no sensor) caught 4 to 13 minutes later (9 to 30 C hotter) or only by guard 4, 2 not by guard 3 at all.
3. A different idea that is not an excuse: start such a kiln with a cold-start rule in the executor (do not drive the middle zone at full duty for 8 minutes while its reading is 18 C under the plan: the overshoot of 40 C over the plan at heat-off is what makes the reading climb). Not studied.

## 6. Not run
Noise 2 C, thermocouple lag 60 s, power 0.8 / 0.9, start 60 C, restart after a stop with hot elements, plants ok2 / nom / large beyond `large_3z` / `large_1z` stored gains, weld points 600 / 1000 / peak - 30 C for variant 2, the target-build stack check (no firmware change remains).
