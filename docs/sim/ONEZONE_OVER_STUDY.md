# ONEZONE-OVER: does a one-zone kiln still over-fire? (2026-12-29)

Host simulation only (`sim_realexec`, real executor and Pico guards), not kiln-verified. Base = the dev tip of 2026-12-29 (with ARRGATE round 3, HOLDCAP, INTBAND, G1FRAME). Runner and rows: `docs/sim/data/onezover/` (`oz_run.py`, `an.py`, `base_rows.csv`, `sweep2_rows.csv`, `r2_base.csv`, `r2_proto.csv`, `onezover_proto.patch.txt`).

## Answer
1. **The over-fire the ROADMAP row describes is not there on this base.** 475 healthy one-zone firings: 1 row over +0.35 cone (+0.51), none of the other 474 above +0.34. The old rows (ok3_1z cone 6 hold 0 +0.59, ownerkiln high bracket +0.79, "+2.2 on heavy ones") were measured before ARRGATE round 3 (the +0.20 cone end behind the ramp lock, the median zone as its own judge in a one-zone kiln) and the HOLDCAP lead-cap end; they now read +0.11 and +0.20.
2. **The preferred rule was built and measured; it changes nothing that matters, so nothing is landed in the firmware.** Rule (prototype, `onezover_proto.patch.txt`, never commit it applied): a one-zone kiln on the ramp to the highest target, every 10 s, asks `hh_heat_end(median)` with the only zone as its judge (0.98 of the plan's heat work to the end of the hold, equal miss, no weak-zone release); true ends the firing as a normal peak end, without the finish-short flag, keeping the ramp's setpoint. Against the base: 4 spot rows and 30 harder rows (thermal mass x1.5 and x2, losses x1.2 and x1.4, power 0.95; hold 60) bit-identical on 24, and on the 6 `okn_high_L` rows +0.01 to +0.02 cone with the same end second. It fires almost never because on this base a one-zone kiln has no heat work to spare on the ramp: the programmed hold counts, and the dwell rules (floor, +0.20 bound, ARRGATE median end) already catch the late arrival. It would add code on the executor path (stack, a new field) for no measured gain, so it is not landed. Step 3 (offset, slide and fault rows) was therefore not run: a rule that is not landed has no fault rows.

## Step 1: base matrix
Plants: `ok3_1z_B` / `ok3_1z_L` (ownerkiln3 variation, autotuned gains without / with model), `ok2_1z_B` / `ok2_1z_L`, `large_1z` (size_6h preset gains), `small_1z` (size_90min preset gains), `okn_nom_L`, `okn_nom_B`, `okn_high_L`, `okn_low_L` (true one-zone ownerkiln, brackets nom / high / low, gains of its autotune with model; `okn_nom_B` without model). Cones 04, 6, 10; holds 0, 10, 60 min; power 100 / 90 / 80 percent; noise 0 and 2 C (p2p). 268 rows (`base_rows.csv`), then 207 rows of power 0.95 to 1.1, losses x1.2, thermal mass x1.5 and x2 (`sweep2_rows.csv`), then the 30 hold-60 rows above. Nothing faults in any of them (0 of 505 faults).

| set | rows | worst over | over +0.35 | under -0.35 (all) | under -0.35, kiln did not finish short |
|---|---|---|---|---|---|
| base matrix | 268 | +0.23 | 0 | 129 | 20 |
| sweep 2 | 207 | +0.51 | 1 | 42 | 7 |
| hold-60 rows | 30 | +0.34 | 0 | 13 | 6 |

"Finished short" rows (112 + 38 + 7) are kilns that cannot reach the cone (ok3, ok2, large at cone 10 even at 100 percent power; every plant at 80 to 90 percent): they end `plateau end, guard 4 or 1 (finished short, no trip)` at -2 to -26 cone. That is the owner rule (a weak kiln finishes short), not an over-fire, and it is unchanged. The true ownerkiln brackets (cone 6, hold 10, 100 percent power): nom +0.06, high +0.20, low 0.00; cone 10 +0.20, +0.19, +0.02; cone 04 -0.02, -0.01, 0.00.

**The one over row** (`small_1z`, cone 10, hold 10, power 1.1, +0.51, 15.5 h): the kiln runs at full duty through the whole last ramp (reading 12 to 15 C under the setpoint), the setpoint reaches the peak at 54000 s, the arrival gate waits 1700 s for the last 3 C, and the ARRGATE floor (75 percent of the 10 min hold counted from arrival, owner ruling PEAKWAIT) then runs 450 s at 1275 C. At cone 10 that is +0.35 cone (stopping the same firing at 55500 s gives +0.16, at 55960 s +0.51): the cone 10 curve is steep there. The cause is the hold floor on a power-limited kiln, not a missing one-zone rule: a three-zone kiln would behave the same. Open, not changed (the floor is an owner ruling).

**Under-fire left by the hold end (not in this package's scope, existing rule):** hold 60 rows end 0.3 to 0.7 cone cold on the ownerkiln brackets (`okn_nom_L` cone 6 -0.63, `okn_low_L` cone 6 -0.63 and cone 10 -0.72, `okn_nom_L` cone 10 -0.41, `okn_high_L` cone 6 -0.37) because the heat-work end (0.98 of the plan, equal miss) closes the hold after the 75 percent floor with the cool-down not counted. Ends by rule over all rows: time end (hold ran), median / hold-heat end (`hh`), lead cap (`wzr7`), finish short.

## Not covered
Offsets, slides, steps and the real-fault rows (not run, nothing landed); two-zone kilns; hold 30 and 180; a measurement on the real kiln; the real kiln's own gains.
