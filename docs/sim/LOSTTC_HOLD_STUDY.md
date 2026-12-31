# LOSTTC-HOLD study (2026-12-30, host simulation, not kiln-verified)

Runner: docs/sim/data/hold60/rev_run.py; rows docs/sim/data/losttch/rows.txt, results rows.csv = base (before any change), rows_new.csv = the rule of section "Rule" (cone error bottom/mid/top = zones 0/1/2).

## Finding
The zone that ends high is the LOST zone itself (zone 0 = bottom in the sim), not a zone with a good thermocouple. The hold is not the cause: it ends by the heat work of the working zones (3783 s, floor 3600 s), never lengthened by the lost zone. The cause is the ride-through duty: the lost zone copies its neighbour's duty times the stored-model ratio (clamped 0.5..1.5). In `nom_3z` cone 6 hold 60 the model says zone 0 needs 1.5 times zone 1; the plant needs 1.12 (own PID before loss 0.68 against 0.61). Zone 0 then runs at about 0.87 and rises about 1.5 C/min to 1261 C (+2.21 cone). With no model (`RX_NOMODEL=7`) duty is 0 and the zone ends -0.54.

## Map (hold 60 unless noted; lost zone error)
- nom_3z (model not matching the plant): lost zone ends high in every cone: zone 0 +2.1/+2.2/+3.0 (cone 04/6/10, loss 20 min into the hold), +2.4/+3.1/+4.1 (loss at hold start), +3.4/+5.8/+7.0 (loss at peak-100 C); zone 1 -0.75/-0.97/-1.38 (mid-hold) to -2.9/-5.6/-7.6 (peak-100); zone 2 +1.3/+1.3/+2.2 to +2.6/+5.0/+5.5. Cone 6 hold 30 (loss +10 min) +1.13, hold 120 +5.02, hold 0 +0.15.
- ok2_3z, ok3_3z (matched models): zone 0 and 2 lost within -0.8..-0.1 (cone 10 ok3 zone 2 -1.3 even without loss, a baseline row). Zone 1 (middle) lost: ok2 cone 6 guard 4 fault at 44865 s (loss at hold start) and 46577 s, -5.4 cone at peak-100; cone 10 peak-100 guard 4; ok3 cone 6 guard 4 / guard 1, -5.1 cone at peak-100. That is a second, separate problem (middle zone), not hold related.
- Two lost: nom_3z zones 0+2 +2.3..+3.7 (bottom) and +1.4..+2.9 (top); zones 0+1 -0.6..-1.2 mid. ok3 cone 6 zones 0+1 -1.1/-0.7/-1.6 (this is the LOSTTC-DUTY clamp/no-heat part, same duty path, not widened here).
- No stored model, ok2/ok3 cone 6: -1.5 cone and guard 1 trips.

## Round 2: ratio of the PID duties at the loss (replaced)
The lost zone copied its reference's PID duty times the ratio of both zones' 180 s mean PID duties. It removed the middle-zone faults, but a loss at peak - 100 C on `nom_3z` got worse (+3.4/+5.8 to +5.1/+6.3 cone, cone 04/6), a middle zone lost at peak - 100 C on a kiln at its power limit fired for 35.9 h (ok2) and 56.5 h (ok3), and ok3 without a model, or with zone 0 lost at peak - 100 C, still faulted.

## What was wrong (round 3, review)
1. **The PID duty is not the heat a zone gets.** In the closed loop the duty moves inside the relay window: a mean duty of 0.88 gave a relay-on share of 0.50, 0.61 gave 0.50, 0.95 gave 0.83. An open-loop zone gives what it is told. A copy of the PID duty therefore overheats the lost zone by 20 percent and more, whatever the ratio.
2. The 180 s mean at the corner between two segments, or while a zone catches up, is not the kiln's ratio (1.62 against 1.41 over a longer time).
3. A ratio learned on a ramp (heat capacity and losses) does not hold in the hold (losses only). In the weakly coupled plant the true ratio goes to 1.05..1.1.
4. At the power limit the reference's duty cannot rise any more. A middle zone that had used 0.83 to 0.95 was held at 0.57 to 0.65 (ratio times 1.0), so the whole kiln crept: 35.9 h and 56.5 h. This is the "lost zone holds the kiln back" case, not a slow kiln: healthy ok2 needs 14.1 h, ok3 19.5 h.
5. A zone that was at full power (its duty "pinned") was declared unusable for learning. It fell back to the model, or to no heat without one: the ok3 rows that did not improve.
6. A lost zone leaves the ramp lock. With the only lagging zone released as weak, the setpoint walked away from it and guard 4 ended the firing (ok3, zone 0 lost at peak - 100 C).

## Rule (`profile_executor_ridethru.c`)
- **Means.** Every zone of a running firing keeps the mean of its relay's on share over 900 s (`rt_on_l`, a true mean while it fills) and over 180 s (`rt_on`), the highest 900 s mean of the firing (`rt_on_pk`) and the mean rate of its setpoint. A probing zone counts with its PID duty. The on shares take whole heater windows only ("Second review", point 1).
- **Ratio.** At the loss: own 900 s mean over that of the reference (the nearest measuring zone on each side), 0.5..2. Copy: the reference's 180 s share now times the ratio. A changed reference set re-scales the ratio by the 900 s means of both sets.
- **Hold.** The part of the ratio away from 1 shrinks with the setpoint's rate against its rate at the loss; in a hold after a loss on a ramp it is 1. A ratio learned in a hold stays.
- **Limit.** When all reference zones are at full power and more than 5 C behind the shared setpoint, or the lost zone was at full power at the loss (or for 900 s since) and any working zone still is at its limit, the lost zone gives at least `rt_on_pk`: the most it gave in this firing, never more than that. When nothing was learned, or the setpoint is more than 200 C (`RT_PK_FAR_C`) above the one at the loss, that number says nothing and the lost zone gives full power like its references.
- **Short pulses** (`rt_render_share`). A copied share under the heater's shortest pulse (10 s of a 60 s window) is saved up and given as one shortest pulse.
- **Guard 1 and 4 "goes on or finishes short"** (`plateau_peers_ok`). A lost zone is left out when at least one other zone beside the tripping one measures. Guard 4's own hand-off, and a kiln with no measuring peer left, are judged as before.
- **Ramp lock** (`ridethru_lock_hold`). At the limit, with the lost zone and every working zone at full power, the setpoint waits while the working zones' mean is more than the lock's band behind.
- **No learned ratio** (under 300 s of learning, reference under 0.1, or guard 4's hand-off of a weak element): the model ratio of before; without a model ratio 1 (point B4 below). Guard 4's hand-off never uses the limit or lock rule.
- State: 8 floats, 2 flags and a mask per zone in `s_exec` (external RAM); `.dram0.data` unchanged (24882 B). `profile_exec_status_t` unchanged. A run start clears all of it; a restart of the board in mid-firing starts learning again.

How far the ratio moves to 1 was measured on 45 rows of the weakly coupled plants (three plants, cones 04/6/10, losses at peak - 300, peak - 100 and in the hold); sum of the worst cone errors: half 43.0, three quarters 34.9, all of it 31.5. In the ownerkiln plants it makes no difference above 0.1 cone.

## Results (123 rows of rows.txt; 120 comparable, three more are the healthy no-model rows)
Loss at peak - 100 C, hold 60, cone error bottom/mid/top (healthy: nom -0.3..+0.3; ok2 -0.08/+0.10/-0.08, 14.1 h, cone 10 33.0 h; ok3 -0.20/+0.20/-0.77, 19.5 h, cone 10 -0.39/+0.21/-1.32, 30.7 h):

| plant, cone | lost zone | base | round 2 | now |
|---|---|---|---|---|
| nom 04 | 0 | +3.39/-0.10/+0.13 11.3 h | +5.11/-0.05/+0.08 11.2 h | +0.58/-0.17/+0.20 11.5 h |
| nom 04 | 1 | +0.12/-2.91/-0.05 11.0 h | +0.10/-0.63/-0.06 10.9 h | +0.09/-0.06/-0.07 10.8 h |
| nom 04 | 2 | +0.22/-0.21/+2.58 11.1 h | +0.20/-0.19/+3.21 11.1 h | +0.28/-0.27/-0.28 11.3 h |
| nom 6 | 0 | +5.76/-0.05/+0.07 9.9 h | +6.25/-0.04/+0.05 9.8 h | +1.25/-0.19/+0.16 9.9 h |
| nom 6 | 1 | +0.10/-5.55/-0.12 9.8 h | +0.10/-0.20/-0.13 9.7 h | +0.11/+0.04/-0.12 9.7 h |
| nom 6 | 2 | +0.37/-0.02/+5.00 9.9 h | +0.38/-0.02/+4.89 9.9 h | +0.28/-0.36/-0.43 9.9 h |
| nom 10 | 0 | +7.03/-0.15/+0.14 16.2 h | +7.02/-0.15/+0.14 16.2 h | +1.30/-0.29/+0.26 16.3 h |
| nom 10 | 1 | +0.18/-7.56/-0.05 16.1 h | +0.10/+0.05/-0.12 16.0 h | +0.11/-0.49/-0.12 16.0 h |
| nom 10 | 2 | +0.28/-0.30/+5.49 16.1 h | +0.28/-0.31/+5.20 16.1 h | +0.28/-0.59/-1.08 16.1 h |
| ok2 04 | 0 | -0.12/+0.01/+0.01 12.1 h | -0.07/+0.02/-0.00 11.8 h | -0.12/+0.01/+0.01 12.0 h |
| ok2 04 | 1 | +0.11/+0.18/+0.16 12.9 h | +0.11/+0.18/+0.16 12.9 h | +0.11/+0.23/+0.17 11.6 h |
| ok2 04 | 2 | -0.06/-0.00/-0.07 12.0 h | -0.07/+0.01/-0.02 11.7 h | -0.06/-0.00/-0.08 12.1 h |
| ok2 6 | 0 | -0.11/+0.06/-0.12 14.0 h | -0.11/+0.06/-0.12 14.0 h | -0.11/+0.06/-0.12 14.0 h |
| ok2 6 | 1 | -5.38/-5.25/-5.32 12.9 h | +0.12/+0.25/+0.14 35.9 h | +0.05/+0.22/+0.04 14.4 h |
| ok2 6 | 2 | -0.13/+0.04/-0.13 14.0 h | -0.13/+0.04/-0.13 14.0 h | -0.13/+0.04/-0.13 14.0 h |
| ok2 10 | 0 | -0.03/+0.18/-0.08 33.1 h | -0.03/+0.18/-0.08 33.1 h | -0.03/+0.18/-0.08 33.1 h |
| ok2 10 | 1 | -9.25/-9.02/-9.23 **guard 4** 16.1 h | +0.20/+0.42/+0.16 34.8 h | +0.20/+0.42/+0.16 34.8 h |
| ok2 10 | 2 | -0.13/+0.08/-0.18 33.0 h | -0.13/+0.08/-0.18 33.0 h | -0.13/+0.08/-0.18 33.0 h |
| ok3 04 | 0 | -0.44/-0.10/-0.18 11.9 h | -0.06/+0.06/-0.05 11.8 h | -0.10/+0.05/-0.04 11.9 h |
| ok3 04 | 1 | +0.21/+0.29/+0.14 12.5 h | +0.21/+0.30/+0.13 12.5 h | +0.24/+0.60/+0.20 11.7 h |
| ok3 04 | 2 | -0.01/-0.06/-0.54 11.9 h | -0.04/-0.03/-0.29 11.6 h | +0.01/-0.06/-0.50 12.0 h |
| ok3 6 | 0 | -5.59/-5.28/-5.92 **guard 4** 11.3 h | -5.59/-5.28/-5.92 **guard 4** 11.3 h | -0.27/+0.07/-0.83 20.1 h |
| ok3 6 | 1 | -5.10/-5.03/-5.51 13.4 h | +0.32/+0.45/-0.14 56.5 h | +0.29/+0.69/-0.29 16.5 h |
| ok3 6 | 2 | -0.26/+0.17/-0.87 14.3 h | -0.26/+0.17/-0.87 14.3 h | -0.26/+0.17/-0.87 14.3 h |
| ok3 10 | 0 | -1.40/-0.80/-2.32 **guard 4** 26.9 h | -1.40/-0.80/-2.32 **guard 4** 26.9 h | -0.39/+0.21/-1.32 30.7 h |
| ok3 10 | 1 | -8.71/-8.29/-9.44 **guard 4** 17.8 h | -2.76/-2.25/-3.61 28.3 h | +0.31/+0.91/-0.62 35.2 h |
| ok3 10 | 2 | -0.40/+0.21/-1.32 30.2 h | -0.40/+0.21/-1.32 30.2 h | -0.40/+0.21/-1.32 30.2 h |

| all rows | base | round 2 | now |
|---|---|---|---|
| mean of the worst cone error | 1.56 | 0.91 | 0.51 |
| rows over +1 cone / under -1 cone | 24 / 35 | 17 / 14 | 2 / 13 (12 are the healthy ok3 cone 10 result of -1.32, one is nom cone 10 zone 2, -1.08) |
| faults | 10 | 3 | 0 |
| longest firing | 33.1 h | 56.5 h | 35.2 h (healthy 33.0 h) |
| worst | +7.03 / -9.44 | +7.02 / -5.92 | +1.30 / -1.32 |

No model, zone 0 lost 20 min into the hold: ok2 -1.53/-1.31/-1.48 and guard 1 to -0.14/+0.04/-0.14; ok3 -1.16/-0.71/-1.63 and guard 1 to -0.22/+0.18/-0.80 in 18.4 h, the healthy result.

More rows (`rows_extra.txt`, `rows_two_lost.txt`, base and new CSV beside them):
- ownerkiln3 cone 04 and 6 lost at peak - 300 C, both brackets, holds 0 and 30, losses at 100/300/600 C: (25 rows) 6 guard 4 faults and 8 more rows 4 to 5 cones low, now none; every zone within -0.94..+0.82. Cone 10 lost at peak - 300 C: middle zone -12 to +0.31/+0.98/-0.53; zone 0 see "Open".
- No model, loss at peak - 100 C: ok2 and ok3 guard 1 in all 6 rows, 7 to 8 cones low, now the healthy result; nom -10 to +0.72 / +0.09 / -1.06 (zone 0/1/2 lost).
- Two lost at peak - 100 C (27 rows): sum of the worst errors 104 to 24, rows more than 1 cone low 16 to 4, rows more than 1 cone high 6 to 7 (nom up to +2.13, before +6.44). ok3 with only the top zone working ends +1.3 (cone 6) and +1.7 (cone 10) in the middle, with only the bottom zone +0.6 and +0.6; before 5 to 9 low.
- Thermocouple lag: 60 s on ok3 as without lag (-0.85..+0.74, no fault; before two faults and two rows 5 cones low). `nom_3z` and `ok2_3z` do not fire with 60 s even healthy (guard 2; guard 6 of the cold start in the harness), so 45 s there: ok2 -0.23..+0.47, before guard 4 and -5.4; nom with zone 0 lost +7.85 to +0.02 (middle zone -1.03), zone 2 +6.54 to -2.35, zone 1 guard 2 as on the base (three hold rows end in guard 2 before the loss, as the base does). This plant swings and is at the edge of guard 2: over lags of 40, 42, 44, 46 and 48 s with one zone lost, guard 2 ends 7 of 15 firings on the base, 2 after the first review, 3 now.
- Healthy: 36 firings (three plants, cones 04/6/10, holds 0/30/60, both ownerkiln3 brackets, lag, 0.8 of the power, no model) bit-identical. Dropouts of 100 s: 2 rows identical, 2 end 0.01 to 0.03 h earlier with the same cones. A 60 s dropout every 900 s: guard 4 / guard 1 to none.
- Real faults of a working zone while another is lost (31 rows: dead element, welded relay, frozen thermocouple): every dead element and frozen reading is found at the same second (one 7 s and one 3 s later), welds within 2 s or earlier. Two ok3 rows with a weld on a zone that is at full power anyway ended in guard 4 before (the drift of point 6, not the weld) and now finish.

### Is no heat better than ratio 1 without a model? No.
Measured before the second review. Loss 60 s into the firing, no model, cone 6 hold 60 (early_nomodel_base.csv, early_nomodel_new.csv):

| plant | lost zone | no heat (base) | ratio 1 |
|---|---|---|---|
| nomB | 0 | -51.76/-0.05/+0.03 11.9 h | -3.72/+0.02/-0.04 10.4 h |
| nomB | 1 | +0.22/-22.20/+0.01 10.8 h | +0.09/+2.98/-0.13 10.1 h |
| nomB | 2 | +0.05/-0.11/-44.57 10.3 h | +0.08/-0.08/-2.59 10.1 h |
| large | 0 | -106.96/-6.52/-4.36 **guard 4** 14.3 h | +0.44/+0.22/+0.22 10.8 h |
| large | 1 | -0.05/-48.83/+0.26 16.2 h | +0.22/+0.69/+0.22 10.8 h |
| large | 2 | -4.13/-6.24/-105.91 **guard 4** 14.5 h | +0.21/+0.22/+0.75 10.8 h |
| small | 0 | -68.63/+0.17/+0.18 13.3 h | +0.66/+0.22/+0.21 13.2 h |
| small | 1 | +0.18/-38.65/+0.18 15.6 h | +0.20/+1.42/+0.20 13.9 h |
| small | 2 | +0.18/+0.17/-68.63 13.5 h | +0.21/+0.20/+1.65 13.5 h |
| tube | 0 | -78.16/-0.40/+0.25 13.3 h | +0.34/+0.02/+0.02 9.6 h |
| tube | 1 | +0.19/-45.03/+0.20 12.7 h | +0.02/+1.00/+0.02 9.6 h |
| tube | 2 | +0.25/-0.40/-79.96 11.0 h | +0.02/+0.02/+1.22 9.6 h |
| ok3 | 0 | -23.11/-16.96/-15.85 23.6 h | -0.38/+0.18/-0.82 18.5 h |
| ok3 | 1 | -15.68/-16.58/-15.66 22.4 h | +0.24/+0.77/-0.33 12.7 h |
| ok3 | 2 | -10.90/-11.37/-16.01 22.2 h | -0.27/+0.17/-0.87 14.7 h |
| ok2 | 0 | -17.39/-16.14/-15.87 22.8 h | +0.00/+0.18/-0.00 14.0 h |
| ok2 | 1 | -15.50/-15.54/-15.30 22.2 h | +0.25/+0.43/+0.24 13.5 h |
| ok2 | 2 | -13.25/-13.24/-14.10 22.5 h | +0.00/+0.18/-0.00 14.6 h |

### Why not a closed loop through the neighbours
A lost zone that is too hot should lower its neighbours' duty. In `nom_3z` a zone 125 C too hot lowers the neighbour's duty by 0.09, that is 0.00075 per C. 0.35 cone is about 6 C, so 0.005 of duty, under the change from one relay window to the next. In the ownerkiln plants the coupling is strong, but there the working zones already take up the difference and the error is small without it. So the remaining error of the weakly coupled plant cannot be measured from the other zones.

### A bad reading before the loss
A thermocouple often fails by drifting first. Rows `rows_bad_reading.txt`: the reading freezes for 200 or 600 s, or slides away at 2 C/min for 900 s, and then opens (loss at peak - 300 and peak - 100). In the ownerkiln plants it changes nothing (or guard 8, 4 or 1 finds the bad reading first, as before). In `nom_3z` the ratio is learned too high: +1.25 becomes +2.09 (200 s), +2.17 (600 s), +2.65 (slide). The 900 s mean and the pull towards 1 bound it; the base is +5.8 without a bad reading.

## Second review (host simulation, rows `rows_hold_loss.txt`, base / first review / now in the CSVs beside it)
1. **Whole windows.** A mean fed every second swings with the relay pulse, and the lost zone latches its duty at one fixed place of its own window. It copied 8 percent too little when the windows of the zones ran together (after a pause) and up to 6 percent too much otherwise. Now one share per finished window: loss at peak - 100 C in `nom_3z`, zone 0: +0.98 to +0.58 (cone 04), +1.58 to +1.25 (cone 6).
2. **Short pulses.** In a drying hold at 120 C the share is 0.08, that is 5 s in 60 s, under the shortest pulse: the lost zone got no heat at all. Now it gets the same heat in 10 s pulses.
3. **The most it gave in this firing** is a low number when the loss came early or in a hold at low temperature. With the stored model's 0.5 for the middle zone it held the whole kiln back: ok2/ok3 cone 6, middle zone lost 200 s into the firing: +0.22 in 16.4 h and guard 4 at 15.4 h, now +0.46 in 13.4 h and +0.78 in 12.4 h.
4. **The ramp waited for ever.** `ridethru_lock_hold` also held the setpoint while a working zone had power left. Only a higher setpoint makes that zone use its power, so the kiln stayed 25 C under a setpoint that never moved again: ok2 cone 6 with one element at 0.8 and its thermocouple lost, 60 h and -1.25 cone (base 24.8 h). Now the ramp waits only while every working zone is at full power: 24.7 h, -0.05/+0.22/+0.08.
5. **Guard 4 beside a lost zone.** The "goes on or finishes short" rule refused to act while any zone rode through, so a kiln that only climbs slowly ended in a guard 4 fault. Real faults keep their fault: a peer more than 160 C lower, no measured current, guard 4's hand-off, nobody else measuring.

| cone 6 hold 60 unless noted | lost | base | first review | now |
|---|---|---|---|---|
| ok3 cone 10, loss at peak - 300 C | 0 | -10.21/-9.78/-10.91 **guard 4** 16.3 h | -10.16/-9.74/-10.87 **guard 4** 16.3 h | -0.39/+0.21/-1.32 30.6 h (healthy) |
| ok3, 0.9 of the power, hold 30 and 2 h at 1100 C, loss at 1000 C | 0 | -5.94/-5.47/-6.28 **guard 4** 14.3 h | the same | -0.33/+0.28/-0.80 27.7 h |
| ok3, loss in a 4 h hold at 120 C | 0 | -2.32/-1.90/-2.59 **guard 4** 27.2 h | -2.41/-2.24/-2.88 **guard 4** 21.8 h | -0.14/+0.19/-0.69 27.4 h |
| ok3, the same | 1 | -4.35/-4.31/-4.75 25.0 h | -0.69/-0.29/-1.27 **guard 4** 19.9 h | +0.26/+0.76/-0.35 17.5 h |
| ok3, loss in a 2 h hold at 600 C | 0 | -2.88/-2.47/-3.13 **guard 4** 21.3 h | -2.42/-2.26/-2.89 **guard 4** 19.6 h | -0.17/+0.19/-0.73 23.1 h |
| ok3, the same | 1 | -3.90/-3.87/-4.31 24.4 h | -0.90/-0.50/-1.47 **guard 4** 17.1 h | +0.26/+0.76/-0.36 14.9 h |
| ok2, the same | 1 | -4.54/-4.42/-4.48 23.4 h | +0.04/+0.21/+0.03 18.7 h | +0.27/+0.44/+0.26 15.9 h |
| nom, the same | 0 / 1 / 2 | +6.19 / -6.22 / +5.16 | -0.57 / -0.13 / +1.93 | -1.02 / -0.40 / +1.56 |
| nom, loss in the 120 C hold (model ratio) | 0 / 1 / 2 | +5.94 / -6.37 / +5.07 | +4.25 / -6.32 / +3.92 | +3.86 / -6.46 / +3.32 |

Tried and left out: a hold's ratio that fades to 1 with the distance from the temperature of the loss (nom, hold at 600 C: -3.84 / +2.65 / -3.71), or that counts as a ramp's ratio from 200 C on (-2.39 / +1.37 / -1.21); half a second less on every pulse for the rounding of the on time (no gain, and it disturbs the current-sensor window); ratio 1 instead of the stored model's when nothing is learned (nom -4.4 / +2.8 / -3.8, no better than the model).

Also run, no new problem: a pause of 10 and 60 min during the loss; the thermocouple back after 10 min and 2 h (no jump); a mains sag of 25 min at 0.4 of the power (guard 1 or 4 ends the firing as on the base, within 9 min of its time; the sag itself is not this package's subject); a coupling matrix; a 30 s heater window; elements of 0.6 size and at 0.6 to 0.8 of their power; 64 rows with a dead, weak, detached or frozen second zone beside the lost one, with and without current sensors (every fault found, 62 at the same second as before this review).

A welded relay of the lost zone itself, with a current sensor: found at the same second as the base where the zone needs less than full power (middle zone, guard 3 at 5.3 h). The bottom zone of ok3 needs full power, so its relay is never commanded off long enough to look (`RIDETHRU_WIN_D_MAX`, 0.95): the base gave it too little heat and found the weld at 5.9 h, now the firing ends as a healthy one. The same weld on a zone that still measures is not found before the end either (19.5 h).

## Third review (host simulation, on the merge with the deleted dwell credit)
1. **A repeating middle-zone drop ended in guard 4** (ok3 cone 6, 20 minutes in every 90: fault at 12.6 h, -3.4/-3.0/-3.8). Cause: the lead back-off. It lowers a zone's heat because another one is behind (relay-on share 1.0 to 0.55), not because the zone needs less. The lost zone copied that lower share, and after the third loss it also had its ratio from its own held-back share (0.57 instead of 0.85). So the zone the back-off waited for lost the heat of both neighbours and fell. Now a measuring zone that is held back (1 C or more) keeps the shares it had before; they are neither learned nor copied. The firing now reaches its end: +0.29/+0.77/-0.21 in 17.6 h (healthy 19.5 h).

| ok3 cone 6 hold 60, middle thermocouple lost from 890 C | result |
|---|---|
| 1 min in 15 / 5 in 30 / 10 in 45 | +0.89 / +0.88 / +0.86 in the middle, 14.6 / 14.7 / 15.1 h |
| 20 in 60 / 20 in 90 / 30 in 90 / 40 in 120 | +0.86 / +0.77 / +0.74 / +0.69 in the middle, 15.3 / 17.6 / 18.1 / 17.1 h |
| the same on ok2 | +0.46 or less, no fault |

The 123 rows of rows.txt: 101 the same, the other 22 within 0.11 cone, no fault (`rows_new.csv` is the new state).

2. **Shortest off time.** A heater set to a shortest off time that does not fit beside the shortest pulse (30 s window, 25 s off) gives a whole window for every pulse, and a lost zone got up to three times its low share. The pulse is now counted as what the heater gives. Such a heater also got full power for a share of one half, because a share above the shortest pulse was passed on without the account: now every share of a heater that only knows whole windows goes through it. The standard heater setting is not touched by either.
3. **Full power at the limit does not over-fire.** 54 rows with a second zone's element at 0.8 of its power (three plants, every lost and weak zone, loss at 200 s, 500 C and 1090 C): the largest error is never larger than the base's. Where the base left a lost middle zone 4 to 9 cones low, or faulted, it now ends up to +2.1 (nom, loss at 500 C) and +1.0 cone (ok3) high; with the full-power branch switched off the nom rows are the same within 0.06 cone, so the rest is the learned or the stored ratio.
4. **Welded relay on the lost zone** (54 rows, three plants, cones 04 / 6 / 10, holds 0 / 60 / 120, loss at 600 C and near the peak). Where guard 3 does not find it before the end, the zone needed full power anyway: the welded zone and its neighbours end at most +0.21 cone over, and +0.43 to +0.46 for the middle zone of ok2, which is the result without a weld (+0.42 / +0.46).
5. **A firing that never ended** (ok2 at 0.8 of the power, middle thermocouple lost at 1000 C: still running after 200 h at -0.93 cone, the study's "over 60 h"). The kiln came to rest at 1064 C just as the first ramp reached its 1090 C target, so the firing was in the hold after it, which the ramp lock keeps from starting. Both working zones lag alike, so no zone is ahead to release them; the setpoint stands, guard 4 has nothing to judge, and the 3 hour stall end looked at ramps only. Beside a lost thermocouple it now looks at such a hold too: finished short after 21.7 h, -6.35/-6.09/-6.26 (healthy 22.0 h, -6.29/-6.03/-6.20). A kiln with all thermocouples has the same rule since HOLDSTAND (docs/sim/STALLEND_STUDY.md). The 23 other rows of weak kilns and small elements, run up to 200 h, all end (longest 85 h) and are the same with and without this change.
6. **How long the shares may stand still.** The memory of a held-back zone has no time limit. Measured with it off, limited to 900 s and unlimited (`docs/sim/data/stallend/holdstand/freeze_rows.csv`): 55 weak-kiln cases at cone 6 hold 60 and 72 with a 4 h or 8 h peak hold or a last ramp of 12 C/h. The back-off lasted up to 14 h. In the long cases no zone moves by more than 0.1 cone. At hold 60 the sum of the largest errors is 76.8 off, 72.5 at 900 s, 70.2 unlimited; the largest over-fire it adds is 0.34 cone (nom, loss at 1090 C: +0.15 to +0.49). Of the +2.1 of the nom row above it is 0.11, of the ok3 row's +1.0 nothing. Two rows need it. ok3 with the middle lost at 1090 C and a weak top: finished short -3.5/-3.3/-4.7 with it off, +0.30/+0.60/-0.88 unlimited. The repeating drop (20 minutes in every 90): guard 4 fault with it off, finished short 3 cones low at 900 s, +0.77 unlimited. It stays unlimited.

## Open
- A weak kiln with a lost thermocouple can go on longer than the healthy one before it finishes (ok2 at 0.8 of the power: 22 h healthy, 36 h with zone 0 lost; ok3 at 0.85, middle and top lost at 1000 C: 72 h and +0.02/+0.73/-0.35, healthy 25 h and -2.96/-2.24/-3.32; the 1000 C hold rows at 0.85: up to 85 h). ok3 after a 2 h hold at 1000 C with the bottom thermocouple lost in it finishes short 0.3 cone lower than the healthy firing (-0.52/-0.20/-1.07).
- The glaze end and the drift end of guards 1 and 4 (`finish_short_glaze_end`, `finish_short_drift_end`) still refuse to act while a peer rides through; no row needed them.
- What is left in the weakly coupled plant (open loop): +1.30 / -1.08 cone for a loss from peak - 100 C on, -1.71 for one at peak - 300 C, +2.4 / -3.1 for a loss at 100 to 300 C, +3.0 / -3.7 for a loss in the first minutes without a model, and with the wrong stored ratio (loss in a drying hold at 120 C) +3.9 / -6.5, about the base for the middle zone.

Plants not in rev_run.py: `nomB_3z` = nom with the gains of preset B and no model, `nomw_3z` = nom at 0.8 of the power, large / small / tube = the harness presets size_6h_3z / size_90min_3z / size_3h_3z.
