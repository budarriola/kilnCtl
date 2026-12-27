# G1NOISE study: guard 1 under reading noise (2026-12-27)

## Answer

1. The G3NOISE finding (3-zone ownerkiln nominal, cone 6, no current sensor: guard 1 ends the firing from 2 C p-p) does not reproduce on origin/dev 0d1f33e8b. 20 seeds: 0 of 20 at 2 C and 0 of 20 at 3 C. At 5 C about 4 of 20 end on guard 1, mostly a real plateau: the kiln is flat at its ceiling near 1085 C. NOCTHOT, which landed since, is the likely reason.
2. Across about 1100 healthy rows (ownerkiln3, ownerkiln2, size_6h 3 zones, size_90min, large one-zone, cones 04 and 6, with and without a current sensor, noise 0 to 5 C p-p, 5 and 8 C heater steps) guard 1 false trips occur only on ceiling-limited kilns, where the reading climbs at about the bar (0.15 C/min) and the end points decide by chance: size_6h cone 6 one 1 C seed, a one-zone ownerkiln (ok3z1, cone 6) and the size_6h preset run as one zone (l1z, not a healthy plant: it fails at noise 0). The window values are corrupted by a limit cycle (size_6h at the ceiling: +-9 C, 480 s period) and by single-sample noise at both ends; neither is a bug in the rule, the mean climb sits at the bar.
3. A rule was built (means of the first and last 60 s block of the window, used only when the tick-to-tick jitter is 0.5 C rms or more, capped at the end-point delta plus 8 x the jitter). It is NOT shipped: the gate failed.
   - Healthy: no net gain. l1z 10 rows differ (3 better, 3 worse, rest SHORT/FAULT swaps); ok3z1 cone 6: 4 rows go SHORT to FAULT guard 1 (noise 3 and 5 C), none the other way. A delayed trip by one window lets the plateau-shape clause refuse "finished short".
   - Faults: with the cap, 0 lost, 0 later than one window in the 3-zone set (252 rows); one-zone set: 2 rows later (ok3z1 cone 6, slide 0.3 C/min, +1800 s, SHORT both times, within one window).
   - Without the cap two size_90min sliding-thermocouple rows were found 3236 and 3836 s later (+177 and +200 C true): the limit cycle makes block means unreliable. The cap fixed them (trip at 27751 s, as base).
   - Two earlier rules also failed: an always-on least-squares fit (R1: ok3z1 SHORT to FAULT, sliding thermocouple found +320 C later) and a fit gated on residual (R2: 1 lost, 6 late).
4. The autotune false trip is real on today's code. One-zone autotune, ownerkiln3, constant heater step (KILN_TCNOISE_LEVEL): c8 seeds 5 and 9, c15 seeds 5 and 9 trip guard 1 at 8.9 to 9.6 h ("rose only 0.4 to 0.8 C in 5.0 min"); seed 77 and every three-zone row (14 rows total, 3-zone 0 trips) are clean. The block rule gives the identical trip times, so it is not an end-point noise problem. Not traced further.

Recommendation: ship nothing for the firing; open a follow-up to trace the one-zone autotune 5-minute window with steps (which value fails), and decide whether ceiling-limited one-zone kilns should finish short by design.

## Data and tools

`docs/sim/data/g1noise/`: `g1n_run.py` (sweep), `g1n_tab.py` (false trips per cell, diff of two CSVs), `g1n_fcmp.py` (own-zone fault comparison), `g1n_at.py` (autotune rows), `g1noise_rule_rejected.patch` (the final rule plus unit test, against 0d1f33e8b), `results/` (base_* = 0d1f33e8b; new_ = R1; n2_ = R2; n3_ = rule without the cap; n4_ = final rule with the cap; base_at.json and n3_at.json autotune).

Faults tested: dead, weak 25 percent, pulled, detached, frozen, sliding (3 and 0.3 C/min); noise 0, 2, 8 C steps; ct 0 and 1; plants ok2, s6h, s90 (3 zones), oz44 and ok3z1 (one zone). Fault comparison counts a trip of a healthy neighbour zone as a false trip, not a detection.

Limits: the autotune rows with the rule use the pre-cap build; the cap changes nothing for steps. ok3 without a current sensor at cone 6 is unusable for guard 1 (a guard 3 false trip at 0.38 h independent of noise). Guard 3 and the ride-through were not touched.
