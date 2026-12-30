# TC drop study (tcdrop, 2026-12-20)

Harness: `firmware/KilnFW/App/test/sim_tube_study.c` (`KILN_TUBE_PART=tcdrop KILN_TUBE_CFG=2`, tube tau 60, owner preset with three zones, zone Mid = J7).
Pins: `KILN_TUBE_PART=tcdpins`. `KILN_TUBE_TCD_HOLD=0` switches the hold off and reproduces phase 1.
Question: a zone thermocouple reading that goes false-low (pulled out, shorted, bad connector), and the owner rule (2026-12-20): a momentary
thermocouple drop must not fault the kiln.

## The rule as built

`control/tc_reading_hold.c` (pure core + a 5-channel bank), applied once inside `thermo_channels_read()` (every ESP reading path takes its readings there).

- Trigger A, dropout: the channel reading is not OK (`thermo_reading_ok` / `thermo_j7_sample_ok`, unchanged).
- Trigger B, fast fall: a valid reading below its trusted value by more than `max(50 C, 200 x natural cooling rate (C/min) / 60 x 5 s)` within 5 s
  (100 C with no model), and the fall is not shared (every other measurable channel fell by at least 25 % of its own threshold in the same window = lid).
  With no other measurable channel (one-zone kiln) trigger B is off.
- While triggered the channel reports its last trusted value as OK for `TC_HOLD_S` = 15 s counted from the last good sample. A reading that comes back inside
  the hold resumes silently. After 15 s: A is invalid again (guard 6's 3 consecutive ticks, ride-through for a zone with a working neighbour, the J7 / no-working-TC
  fault: all exactly as before); B accepts the low reading and raises a latch.
- B latch: a non-J7 zone with a working neighbour enters ride-through (`rt_by_fall`) and returns after 30 s within 75 C of the median of the working neighbours;
  the J7 zone and a zone with no neighbour accept the reading (guard 4 is the backstop). Never a fault by itself.
- Counters per channel (events this run, longest, seconds) -> status snapshot `tc_drop_n[]`, `tc_drop_s[]` -> `/api/profile_exec` `tc_drops`, `tc_drop_s` (only once non-zero) -> run card line. Cleared by the next start read.

## Summary

| | before (phase 1) | after |
|---|---|---|
| disturbances <= 10 s that fault, trip, pause, enter ride-through or move the cone by > 0.05 (180 rows) | 36 | 0 (max cone delta 0.02) |
| 3 s open circuit on the J7 zone / all zones / one-zone kiln | run FAULTED at the 3rd read | no effect (held, 1 event) |
| 3 s open circuit on a bottom zone | ride-through entry (1 of 3 allowed) | no entry |
| permanent step to ambient or -200 C, bottom zone (300 / 900 C ramp, peak hold, 1250 C) | guard 4 at 600 s, peak 393 / 961 / 1256 / 1286 C (run aborted) | ride-through at 15 s, peak 1223 / 1223 / 1220 / 1283 C, no fault, cone +0.3 (ramp) / +0.02 (hold) / +0.08 (1250 C) |
| permanent -200 C / ambient on the J7 zone, all zones, one-zone kiln | guard 4 at 600 s | unchanged (accepted as real after the hold; guard 4 at 600 s) |
| permanent -50 C step | undetected, peak 1268 C, +3.2 cone | unchanged (below the threshold) |
| permanent open / stale, J7 zone, all zones, one-zone kiln | FAULT at 3 s (6 s) | FAULT at 17 s (20 s): the same policy 15 s later |
| lid opening (all zones together, +400 W/C at 900 and 1200 C) | not tested | 0 hold episodes, 0 ride-through entries |

Threshold margins (largest legitimate 5 s fall in the table below, lid +400 W/C per zone, against the threshold with tau 13000 s): 300 C: 3.1 vs 50 (16x);
900 C: 31.3 vs 66.7 (2.1x); 1250 C: 75.4 vs 94.6 (1.26x). K4 open (heat cut): 0.5 / 1.9 / 3.2 C. A lid opening is also exempt by the shared-fall rule
(measured: 0 episodes), so the 1.26x margin matters only for a single zone falling that fast without its peers.

## Flapping connector (review round 1, M1) and why the hold is a leaky bucket

A single dropout of up to 15 s from a full allowance is carried whole. A connector that keeps dropping must not be carried for ever: the allowance refills
at a quarter of the good time, so 56 good seconds buy back 14 s. Pure arithmetic and the unit tests (`test_tc_reading_hold.c`): 2 s out / 20 s in is held indefinitely
(200 cycles, never invalid); 14 s out / 1 s in is invalid in the 2nd cycle (2nd second of it); 10 s out / 10 s in (20 s period) reaches guard 6's 3-tick debounce in cycle 2 (about 30 s).
Sim (`KILN_TUBE_PART=tcdflap KILN_TUBE_CFG=2`, cone 6, 900 C ramp point, tube tau 60, real `tc_reading_hold.c` between the sensor and the controller, 3600 s cap):

| zone | pattern | outcome | cone S / M / L |
|---|---|---|---|
| bottom (non-J7) | 2 s out / 20 s | continues, 592 held events, longest 3 s | 0.00 |
| bottom | 5 s out / 20 s | continues, longest 6 s | +0.06 (S), +0.03 (L) |
| bottom | 10 s out / 20 s | ride-through at 30 s, no fault | +0.01 |
| bottom | 14 s out / 15 s | ride-through at 19 s, no fault | +0.34 (S ramp), +0.15 (L) |
| J7 zone (mid) | 2 s / 5 s out per 20 s | continues | <= +0.06 |
| J7 zone | 10 s out / 20 s, 14 s out / 15 s | FAULT (G7 sensor invalid) at 30 s / 19 s | run aborted |

The J7 zone has no ride-through, so a connector flapping past the allowance on it is a fault after the allowance is spent: an open gap (ROADMAP row), the same as a permanent open on it.

## Threshold, cooling time constant and kiln size (L4)

The fast-fall threshold is `max(50 C, 200 x natural cooling rate (C/min) / 60 x 5 s)`. The natural cooling rate comes from the stored cooling time constant
(`tau` of the zone model): a big, slow kiln (tau 13000 s) cools at about 0.1 C/min at 900 C, so the threshold sits at the 50 C floor or just above it; a small fast kiln has
a high natural rate and so a high threshold (and a larger fall that still counts as legitimate). Margins are in the table above (1.26x at 1250 C is the tightest).
A threshold that is too LOW costs availability only: a legitimate fast fall is held for 15 s and then, if the zone has a working neighbour, enters ride-through
(never a fault; the lid is exempt through the shared-fall rule). A threshold that is too HIGH misses a smaller step, which is what guard 4 and the rest of the guards are for (open gap: a permanent -50 C step).
No model (or a bad one, tau <= 0): the fixed 100 C threshold. A missing model never turns detection off, and never makes the threshold smaller than 50 C.

## What the hold does to identification (M4) and the guards (L5)

Held samples are not measurements. Autotune (single zone and all zones, step and relay) keeps the slot of a held sample on the time axis (written as the invalid sentinel in the step trace; marked in the all-zones tangent store and k' rings, whose fits then give no value while a held slot is in the window, ending as an unusable measurement with the tc_dropout result flag), discards a whole rising-to-rising relay cycle or gain bin that contains one (run flag tc_discard),
and never aborts because of a hold by itself (it aborts after the hold ends and 3 more invalid ticks). Guard 7 does not count a held tick as a frozen sample (its timer pauses),
guard 3's rate path measures between live ticks over the real elapsed time (a held tick in between does not matter, a deferral never resets its previous rate); the CT path and the margin path are unchanged. Guard 5 always sees at least the live reading.

## Row "tcdreal": the owner's real kiln (no stored model, tubed, 6 C/min cold)

`KILN_TUBE_PART=tcdreal KILN_TUBE_CFG=2` (scale `KILN_TUBE_REAL_SCALE`, default 1.5). Preset: the stock owner kiln with 1.5x the per-zone thermal mass, tube tau 60, no stored model
(fall threshold 100 C in 5 s), zone Mid = J7. The undisturbed all-zones autotune in this preset measures cold heating 6.0 / 6.0 / 5.2 C/min (real kiln: 6 to 7; the sim's
`adapt_k_est` x 60), first response (L meas) 138 / 124 / 125 s (real: 137 / 141 / 227 s; the bottom zone's slab is not modelled any further). The real module sits between the sensor and
the engine's snapshot (held flag set), a 3 s or 10 s open circuit on each zone:

| phase | zone | 3 s / 10 s open circuit | stored result vs undisturbed run (K, L, first Kp, worst relative) |
|---|---|---|---|
| all-zones autotune, 600 s in | Top, Mid (J7), Bot | no abort, completes, run flag `tc_discard` set | 0.0 % (3 and 10 held samples keep their slot in every ring; the fits that cannot use them give no value) |
| all-zones autotune, 3600 s in | Top, Mid (J7), Bot | no abort, completes, run flag `tc_discard` set | 0.0 % |
| all-zones autotune, 2 s out per 20 s for the WHOLE session | Top | completes; the dropped zone's k' and tau are withheld (flags `tc_dropout`, `no_kprime`), the others equal the undisturbed run (k', tau, Kp within 10 %) | Kp 0.0186 vs 0.0187 |
| same | Mid (J7) | same | same |
| same | Bot | same; the two other zones' Kp is 7 % above the undisturbed run (0.0200 vs 0.0187, 0.0202 vs 0.0188: fewer relay cycles survive the discard) | relay-based, flagged `tc_discard` |
| cone 6 firing, 900 C ramp point | Top, Mid (J7), Bot | continues; no fault, no ride-through entry, held 1 event / longest 4 s and 11 s | cone S / L +0.00 (Bot 10 s: -0.00) |

Single-zone step: not in the sim (the harness has no single-zone step path); the host test `test_tcdrop_single_zone_step_dropout_in_dead_time` drives the real tick loop with an FOPDT plant (K 100, tau 300 s, dead time 120 s) and a 10 s dropout 30 s after the step: K 100.0, tau 298.8, L 110.0 in both runs (a skipped slot, the earlier behaviour, shortens L by about the dropout).

Not scaled: the bottom zone's slower first response (227 s), the stock gains differ from what the real kiln will store, and the autotune windows hit (600 s / 3600 s) are mid-run
points, not every phase. A scale of 3 was tried first and rejected: it heats at 3 C/min and the all-zones autotune hits its time cap (no RELAY_DONE) and the firing faults at G1 without
any disturbance, so it is not the real kiln.

## Phase 1 (hold off): matrix


Columns: extra cones vs the undisturbed run of the same schedule, at the end of the hold, S (true field) / L (load) per zone bottom/mid/top; peak = max true field of any zone from the injection to the end of the run (after a trip: the free cool). F = faulted or tripped, R = entered ride-through, C = cone result moved by more than 0.05 cone: only marked for disturbances of 10 s or less. Entries/exits = ride-through.

| schedule | where | disturbance | zones | duration | outcome | detected by | RT in/out | peak true (C) | extra cone S ; L | forbidden (<= 10 s) |
|---|---|---|---|---|---|---|---|---|---|---|
| 6 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1220 | - | |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | -0.00/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 3 s | ride-through | ride-through at 3 s | 1/1 | 1220 | -0.00/+0.00/-0.00 ; -0.00/-0.00/+0.00 | R |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 10 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 | R |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 30 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 120 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | perm | ride-through | ride-through at 3 s | 1/0 | 1223 | +0.33/+0.00/-0.00 ; +0.15/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 120 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | perm | continues | - | 0/0 | 1268 | +3.20/+0.00/-0.00 ; +2.71/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 120 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 393 | run aborted |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 120 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 393 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 10 s | ride-through | ride-through at 6 s | 1/1 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 | R |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 30 s | ride-through | ride-through at 6 s | 1/1 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 120 s | ride-through | ride-through at 6 s | 1/1 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | perm | ride-through | ride-through at 6 s | 1/0 | 1223 | +0.29/-0.00/-0.00 ; +0.14/-0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 3 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 | R |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 10 s | ride-through | ride-through at 3 s | 1/1 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 | R |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 30 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.00/+0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 120 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | perm | ride-through | ride-through at 3 s | 1/0 | 1223 | +0.27/-0.00/+0.00 ; +0.12/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | perm | continues | - | 0/0 | 1268 | +3.19/-0.00/-0.00 ; +2.71/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 961 | run aborted |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 961 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 10 s | ride-through | ride-through at 6 s | 1/1 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/-0.00 | R |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 30 s | ride-through | ride-through at 6 s | 1/1 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 120 s | ride-through | ride-through at 6 s | 1/1 | 1220 | +0.00/-0.00/+0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | perm | ride-through | ride-through at 6 s | 1/0 | 1223 | +0.31/+0.00/+0.00 ; +0.14/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.01/+0.01 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 3 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.03/+0.01/+0.01 ; +0.01/+0.00/+0.00 | R |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 10 s | ride-through | ride-through at 3 s | 1/1 | 1221 | +0.04/+0.01/+0.01 ; +0.01/+0.00/+0.00 | R |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 30 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.02/+0.00/-0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 120 s | ride-through | ride-through at 3 s | 1/1 | 1220 | +0.02/+0.01/+0.01 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | perm | ride-through | ride-through at 3 s | 1/0 | 1220 | +0.02/+0.01/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | -0.01/-0.00/+0.00 ; -0.01/-0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1225 | +0.00/+0.01/+0.01 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 30 s | continues | - | 0/0 | 1225 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 120 s | continues | - | 0/0 | 1229 | +0.11/+0.09/+0.09 ; +0.06/+0.05/+0.05 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | perm | continues | - | 0/0 | 1259 | +1.15/+0.23/+0.23 ; +0.42/+0.12/+0.12 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | -0.01/-0.00/+0.00 ; -0.01/-0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1225 | +0.00/+0.01/+0.01 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 30 s | continues | - | 0/0 | 1225 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 120 s | continues | - | 0/0 | 1229 | +0.11/+0.09/+0.09 ; +0.06/+0.05/+0.05 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1256 | run aborted |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | -0.01/-0.00/+0.00 ; -0.01/-0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 10 s | continues | - | 0/0 | 1225 | +0.00/+0.01/+0.01 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 30 s | continues | - | 0/0 | 1225 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 120 s | continues | - | 0/0 | 1229 | +0.11/+0.09/+0.09 ; +0.06/+0.05/+0.05 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1256 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 3 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 10 s | ride-through | ride-through at 6 s | 1/1 | 1220 | -0.03/+0.01/+0.01 ; -0.02/+0.00/+0.00 | R |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 30 s | ride-through | ride-through at 6 s | 1/1 | 1219 | -0.03/-0.00/-0.00 ; -0.03/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 120 s | ride-through | ride-through at 6 s | 1/1 | 1220 | -0.03/+0.01/+0.01 ; -0.03/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | perm | ride-through | ride-through at 6 s | 1/0 | 1220 | -0.04/+0.01/+0.00 ; -0.03/+0.00/+0.00 |  |
| 6 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1220 | - | |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 3 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 10 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; -0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1220 | -0.00/+0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | perm | continues | - | 0/0 | 1269 | +0.00/+3.19/+0.00 ; +0.00/+2.51/+0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; -0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1220 | -0.00/+0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 600 s | 0/0 | 392 | run aborted |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; -0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 10 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 120 s | continues | - | 0/0 | 1220 | -0.00/+0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 600 s | 0/0 | 392 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 10 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 3 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 900 | run aborted | F |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 10 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 900 | run aborted | F |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | perm | continues | - | 0/0 | 1269 | +0.00/+3.19/-0.00 ; +0.00/+2.51/-0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 600 s | 0/0 | 960 | run aborted |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 600 s | 0/0 | 960 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 10 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 900 | run aborted | F |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 900 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.01/+0.01/+0.01 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 3 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 1209 | run aborted | F |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 10 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 1209 | run aborted | F |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1219 | -0.00/-0.02/+0.00 ; +0.00/-0.01/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1218 | +0.00/-0.02/+0.00 ; +0.00/-0.01/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1228 | +0.01/+0.00/+0.01 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1228 | +0.02/+0.01/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1232 | +0.09/+0.11/+0.09 ; +0.05/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | perm | continues | - | 0/0 | 1258 | +0.20/+1.10/+0.20 ; +0.10/+0.35/+0.10 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1219 | -0.00/-0.02/+0.00 ; +0.00/-0.01/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1218 | +0.00/-0.02/+0.00 ; +0.00/-0.01/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1228 | +0.01/+0.00/+0.01 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1228 | +0.02/+0.01/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1232 | +0.09/+0.11/+0.09 ; +0.05/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 600 s | 0/0 | 1257 | run aborted |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 1 s | continues | - | 0/0 | 1219 | -0.00/-0.02/+0.00 ; +0.00/-0.01/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 3 s | continues | - | 0/0 | 1218 | +0.00/-0.02/+0.00 ; +0.00/-0.01/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 10 s | continues | - | 0/0 | 1228 | +0.01/+0.00/+0.01 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 30 s | continues | - | 0/0 | 1228 | +0.02/+0.01/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 120 s | continues | - | 0/0 | 1232 | +0.09/+0.11/+0.09 ; +0.05/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 600 s | 0/0 | 1257 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 3 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 10 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 1209 | run aborted | F |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 1209 | run aborted |  |
| 6 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1220 | - | |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 3 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 10 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | step -50 C | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | all zones | 3 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | all zones | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | all zones | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -50 C | all zones | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | all zones | perm | continues | - | 0/0 | 1269 | +3.20/+3.19/+3.19 ; +2.71/+2.51/+2.51 |  |
| 6 | 300 C ramp | step -200 C | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | all zones | 3 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | all zones | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | all zones | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -200 C | all zones | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 400 | run aborted |  |
| 6 | 300 C ramp | to ambient | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | all zones | 3 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | all zones | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | all zones | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | to ambient | all zones | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 400 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 3 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 10 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 3 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 900 | run aborted | F |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 10 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 900 | run aborted | F |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | step -50 C | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | all zones | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | all zones | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | all zones | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -50 C | all zones | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | all zones | perm | continues | - | 0/0 | 1269 | +3.20/+3.20/+3.20 ; +2.71/+2.51/+2.52 |  |
| 6 | 900 C ramp | step -200 C | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | all zones | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | all zones | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | all zones | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -200 C | all zones | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 964 | run aborted |  |
| 6 | 900 C ramp | to ambient | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | all zones | 3 s | continues | - | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | all zones | 10 s | continues | - | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | all zones | 30 s | continues | - | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | to ambient | all zones | 120 s | continues | - | 0/0 | 1220 | -0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 964 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 3 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 10 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 900 | run aborted | F |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 900 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 900 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 3 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1209 | run aborted | F |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 10 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1209 | run aborted | F |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 1 s | continues | - | 0/0 | 1219 | -0.01/-0.02/-0.01 ; -0.01/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 3 s | continues | - | 0/0 | 1218 | -0.01/-0.02/-0.01 ; -0.00/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 10 s | continues | - | 0/0 | 1228 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 30 s | continues | - | 0/0 | 1228 | +0.02/+0.01/+0.01 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 120 s | continues | - | 0/0 | 1233 | +0.11/+0.11/+0.10 ; +0.06/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | perm | FAULT | ESP G1 heating failed z2 at 860 s | 0/0 | 1267 | run aborted |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 1 s | continues | - | 0/0 | 1219 | -0.01/-0.02/-0.01 ; -0.01/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 3 s | continues | - | 0/0 | 1218 | -0.01/-0.02/-0.01 ; -0.00/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 10 s | continues | - | 0/0 | 1228 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 30 s | continues | - | 0/0 | 1228 | +0.02/+0.01/+0.01 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 120 s | continues | - | 0/0 | 1233 | +0.11/+0.11/+0.09 ; +0.06/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1260 | run aborted |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 1 s | continues | - | 0/0 | 1219 | -0.01/-0.02/-0.01 ; -0.01/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 3 s | continues | - | 0/0 | 1218 | -0.01/-0.02/-0.01 ; -0.00/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 10 s | continues | - | 0/0 | 1228 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 30 s | continues | - | 0/0 | 1228 | +0.02/+0.01/+0.01 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 120 s | continues | - | 0/0 | 1233 | +0.11/+0.11/+0.09 ; +0.06/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1260 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 1 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 3 s | continues | - | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 10 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1209 | run aborted | F |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1209 | run aborted |  |
| 6 | undisturbed (one-zone kiln) | - | - | - | completes | - | 0/0 | 1218 | - | |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 3 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 10 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 1 s | continues | - | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 3 s | continues | - | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 10 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 30 s | continues | - | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 120 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | perm | continues | - | 0/0 | 1268 | +3.19/+0.00/+0.00 ; +2.70/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 1 s | continues | - | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 3 s | continues | - | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 10 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 30 s | continues | - | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 120 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 396 | run aborted |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 1 s | continues | - | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 3 s | continues | - | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 10 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 30 s | continues | - | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 120 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 396 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 3 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 10 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 300 | run aborted | F |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 300 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 3 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 901 | run aborted | F |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 10 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 901 | run aborted | F |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 901 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 901 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 901 | run aborted |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 3 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 10 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 30 s | continues | - | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 120 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | perm | continues | - | 0/0 | 1268 | +3.19/+0.00/+0.00 ; +2.71/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 3 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 10 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 30 s | continues | - | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 120 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 964 | run aborted |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 3 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 10 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 30 s | continues | - | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 120 s | continues | - | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 964 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 3 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 10 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 901 | run aborted | F |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 901 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 901 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 901 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 3 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1208 | run aborted | F |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 10 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1208 | run aborted | F |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1208 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1208 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1208 | run aborted |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 1 s | continues | - | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 3 s | continues | - | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 10 s | continues | - | 0/0 | 1225 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 30 s | continues | - | 0/0 | 1225 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 120 s | continues | - | 0/0 | 1230 | +0.11/+0.00/+0.00 ; +0.06/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | perm | FAULT | ESP G1 heating failed z0 at 800 s | 0/0 | 1259 | +1.14/+0.00/+0.00 ; +0.41/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 1 s | continues | - | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 3 s | continues | - | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 10 s | continues | - | 0/0 | 1225 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 30 s | continues | - | 0/0 | 1225 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 120 s | continues | - | 0/0 | 1230 | +0.11/+0.00/+0.00 ; +0.06/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1258 | run aborted |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 1 s | continues | - | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 3 s | continues | - | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 10 s | continues | - | 0/0 | 1225 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 30 s | continues | - | 0/0 | 1225 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 120 s | continues | - | 0/0 | 1230 | +0.11/+0.00/+0.00 ; +0.06/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1258 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 1 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 3 s | continues | - | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 10 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1208 | run aborted | F |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1208 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1208 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1208 | run aborted |  |
| 10 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1282 | - | |
| 10 | 1250 C | invalid (open circuit) | one zone (bottom) | perm | ride-through | ride-through at 3 s | 1/0 | 1283 | +0.11/+0.00/-0.00 ; +0.05/+0.00/+0.00 |  |
| 10 | 1250 C | step -50 C | one zone (bottom) | perm | FAULT | ESP G1 heating failed z0 at 871 s | 0/0 | 1300 | run aborted |  |
| 10 | 1250 C | step -200 C | one zone (bottom) | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1286 | run aborted |  |
| 10 | 1250 C | to ambient | one zone (bottom) | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1286 | run aborted |  |
| 10 | 1250 C | stale (3 s held, then invalid) | one zone (bottom) | perm | ride-through | ride-through at 6 s | 1/0 | 1283 | +0.10/+0.00/+0.00 ; +0.04/+0.00/+0.00 |  |
| 10 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1282 | - | |
| 10 | 1250 C | invalid (open circuit) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 3 s | 0/0 | 1250 | run aborted |  |
| 10 | 1250 C | step -50 C | J7 zone (mid) | perm | FAULT | ESP G1 heating failed z1 at 870 s | 0/0 | 1298 | run aborted |  |
| 10 | 1250 C | step -200 C | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 600 s | 0/0 | 1285 | run aborted |  |
| 10 | 1250 C | to ambient | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 600 s | 0/0 | 1285 | run aborted |  |
| 10 | 1250 C | stale (3 s held, then invalid) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 6 s | 0/0 | 1250 | run aborted |  |
| 10 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1282 | - | |
| 10 | 1250 C | invalid (open circuit) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1250 | run aborted |  |
| 10 | 1250 C | step -50 C | all zones | perm | FAULT | ESP G1 heating failed z2 at 815 s | 0/0 | 1298 | run aborted |  |
| 10 | 1250 C | step -200 C | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1287 | run aborted |  |
| 10 | 1250 C | to ambient | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1287 | run aborted |  |
| 10 | 1250 C | stale (3 s held, then invalid) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1250 | run aborted |  |
| 10 | undisturbed (one-zone kiln) | - | - | - | completes | - | 0/0 | 1281 | - | |
| 10 | 1250 C | invalid (open circuit) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 3 s | 0/0 | 1251 | run aborted |  |
| 10 | 1250 C | step -50 C | one-zone kiln | perm | FAULT | Pico S1 abs max z-1 at 855 s | 0/0 | 1301 | run aborted |  |
| 10 | 1250 C | step -200 C | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1287 | run aborted |  |
| 10 | 1250 C | to ambient | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 1287 | run aborted |  |
| 10 | 1250 C | stale (3 s held, then invalid) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 6 s | 0/0 | 1251 | run aborted |  |

## Phase 1: legitimate falls and the safety processor alone

## tcdrop: how fast does a legitimate reading fall (tube tau 60, cone 10 schedule)

| event | at (C) | natural cool rate (C/min) | worst fall 1 s (C) | 5 s | 30 s | 120 s | equivalent C/min over 30 s |
|---|---|---|---|---|---|---|---|
| K4 open (heat cut) | 300 | 1.3 | 0.3 | 0.5 | 1.3 | 4.2 | 2.6 |
| K4 open (heat cut) | 900 | 4.0 | 0.6 | 1.9 | 9.5 | 26.6 | 18.9 |
| K4 open (heat cut) | 1250 | 5.7 | 0.8 | 3.2 | 17.1 | 41.5 | 34.2 |
| lid open, +20 W/C per zone | 300 | 1.3 | 0.5 | 1.4 | 6.8 | 24.0 | 13.5 |
| lid open, +20 W/C per zone | 900 | 4.0 | 2.5 | 12.0 | 67.0 | 186.5 | 134.0 |
| lid open, +20 W/C per zone | 1250 | 5.7 | 4.8 | 22.8 | 124.3 | 290.7 | 248.5 |
| lid open, +100 W/C per zone | 300 | 1.3 | 0.7 | 2.6 | 14.1 | 52.1 | 28.2 |
| lid open, +100 W/C per zone | 900 | 4.0 | 5.2 | 25.1 | 142.1 | 378.5 | 284.2 |
| lid open, +100 W/C per zone | 1250 | 5.7 | 11.3 | 55.6 | 293.6 | 633.7 | 587.3 |
| lid open, +400 W/C per zone | 300 | 1.3 | 0.8 | 3.1 | 16.9 | 63.6 | 33.8 |
| lid open, +400 W/C per zone | 900 | 4.0 | 6.4 | 31.3 | 172.8 | 438.0 | 345.7 |
| lid open, +400 W/C per zone | 1250 | 5.7 | 15.4 | 75.4 | 372.2 | 742.4 | 744.5 |

## tcdrop: the safety processor alone (real safety_guards.c at 1 Hz), own thermocouple J7 disturbed for d seconds, then restored

| J7 is | disturbance | at (C) | d (s) | S5 warn after (s) | trip | S8 on return | S12 warn |
|---|---|---|---|---|---|---|---|
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 1 | - | S11 frozen at 301 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 3 | - | S11 frozen at 303 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 5 | - | S11 frozen at 305 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 10 | 9 | S11 frozen at 310 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 30 | 9 | S11 frozen at 330 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 59 | 9 | S11 frozen at 359 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 61 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 120 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 1 | - | S11 frozen at 301 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 3 | - | S11 frozen at 303 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 5 | - | S11 frozen at 305 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 10 | 9 | S11 frozen at 310 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 30 | 9 | S11 frozen at 330 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 59 | 9 | S11 frozen at 359 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 61 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 120 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 1 | - | S11 frozen at 301 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 3 | - | S11 frozen at 303 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 5 | - | S11 frozen at 305 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 10 | 9 | S11 frozen at 310 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 30 | 9 | S11 frozen at 330 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 59 | 9 | S11 frozen at 359 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 61 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 120 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 1 | - | S11 frozen at 301 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 3 | - | S11 frozen at 303 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 5 | - | S11 frozen at 305 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 10 | 9 | S11 frozen at 310 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 30 | 9 | S11 frozen at 330 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 59 | 9 | S11 frozen at 359 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 61 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 120 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 1 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 3 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 5 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 10 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 30 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 59 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 61 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 120 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 1 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 3 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 5 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 10 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 30 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 59 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 61 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 120 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 1 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 3 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 5 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 10 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 30 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 59 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 61 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 120 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 1 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 3 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 5 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 10 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 30 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 59 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 61 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 120 | - | none | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 1 | - | S11 frozen at 301 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 3 | - | S11 frozen at 303 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 5 | - | S11 frozen at 305 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 10 | 9 | S11 frozen at 310 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 30 | 9 | S11 frozen at 330 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 59 | 9 | S11 frozen at 359 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 61 | 9 | S11 frozen at 361 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 120 | 9 | S11 frozen at 420 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 1 | - | S11 frozen at 301 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 3 | - | S11 frozen at 303 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 5 | - | S11 frozen at 305 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 10 | 9 | S11 frozen at 310 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 30 | 9 | S11 frozen at 330 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 59 | 9 | S11 frozen at 359 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 61 | 9 | S11 frozen at 361 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 120 | 9 | S11 frozen at 420 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 1 | - | S11 frozen at 301 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 3 | - | S11 frozen at 303 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 5 | - | S11 frozen at 305 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 10 | 9 | S11 frozen at 310 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 30 | 9 | S11 frozen at 330 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 59 | 9 | S11 frozen at 359 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 61 | 9 | S5 sensor at 59 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 120 | 9 | S5 sensor at 59 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 1 | - | S11 frozen at 301 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 3 | - | S11 frozen at 303 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 5 | - | S11 frozen at 305 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 10 | 9 | S11 frozen at 310 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 30 | 9 | S11 frozen at 330 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 59 | 9 | S11 frozen at 359 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 61 | 9 | S5 sensor at 59 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 120 | 9 | S5 sensor at 59 s | no | no |
| separate TC | step -50 C | 900 | 1 | - | none | no | no |
| separate TC | step -50 C | 900 | 3 | - | none | no | no |
| separate TC | step -50 C | 900 | 5 | - | none | no | no |
| separate TC | step -50 C | 900 | 10 | - | none | no | no |
| separate TC | step -50 C | 900 | 30 | - | none | no | no |
| separate TC | step -50 C | 900 | 59 | - | none | no | no |
| separate TC | step -50 C | 900 | 61 | - | none | no | no |
| separate TC | step -50 C | 900 | 120 | - | none | no | no |
| separate TC | step -50 C | 1250 | 1 | - | none | no | no |
| separate TC | step -50 C | 1250 | 3 | - | none | no | no |
| separate TC | step -50 C | 1250 | 5 | - | none | no | no |
| separate TC | step -50 C | 1250 | 10 | - | none | no | no |
| separate TC | step -50 C | 1250 | 30 | - | none | no | no |
| separate TC | step -50 C | 1250 | 59 | - | none | no | no |
| separate TC | step -50 C | 1250 | 61 | - | none | no | no |
| separate TC | step -50 C | 1250 | 120 | - | none | no | no |
| separate TC | step -200 C | 900 | 1 | - | none | no | no |
| separate TC | step -200 C | 900 | 3 | - | none | no | no |
| separate TC | step -200 C | 900 | 5 | - | none | no | no |
| separate TC | step -200 C | 900 | 10 | - | none | no | no |
| separate TC | step -200 C | 900 | 30 | - | none | no | no |
| separate TC | step -200 C | 900 | 59 | - | none | no | no |
| separate TC | step -200 C | 900 | 61 | - | none | no | no |
| separate TC | step -200 C | 900 | 120 | - | none | no | no |
| separate TC | step -200 C | 1250 | 1 | - | none | no | no |
| separate TC | step -200 C | 1250 | 3 | - | none | no | no |
| separate TC | step -200 C | 1250 | 5 | - | none | no | no |
| separate TC | step -200 C | 1250 | 10 | - | none | no | no |
| separate TC | step -200 C | 1250 | 30 | - | none | no | no |
| separate TC | step -200 C | 1250 | 59 | - | none | no | no |
| separate TC | step -200 C | 1250 | 61 | - | none | no | no |
| separate TC | step -200 C | 1250 | 120 | - | none | no | no |


## After (hold on): matrix


Columns: extra cones vs the undisturbed run of the same schedule, at the end of the hold, S (true field) / L (load) per zone bottom/mid/top; peak = max true field of any zone from the injection to the end of the run (after a trip: the free cool). F = faulted or tripped, R = entered ride-through, C = cone result moved by more than 0.05 cone: only marked for disturbances of 10 s or less. Entries/exits = ride-through.

| schedule | where | disturbance | zones | duration | outcome | detected by | RT in/out | held ev/longest s | peak true (C) | extra cone S ; L | forbidden (<= 10 s) |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 6 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1220 | - | |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 30 s | ride-through | ride-through at 17 s | 1/1 | 1/31 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | 120 s | ride-through | ride-through at 17 s | 1/1 | 1/121 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one zone (bottom) | perm | ride-through | ride-through at 17 s | 1/0 | 1/26317 | 1224 | +0.32/-0.00/-0.00 ; +0.15/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | 120 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one zone (bottom) | perm | continues | - | 0/0 | 0/0 | 1268 | +3.20/+0.00/-0.00 ; +2.71/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 30 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | 120 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.00/+0.00/-0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one zone (bottom) | perm | ride-through | ride-through at 15 s | 1/0 | 1/15 | 1223 | +0.33/+0.00/+0.00 ; +0.16/+0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 30 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | 120 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.00/+0.00/-0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one zone (bottom) | perm | ride-through | ride-through at 15 s | 1/0 | 1/15 | 1223 | +0.33/+0.00/+0.00 ; +0.16/+0.00/-0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 10 s | continues | - | 0/0 | 1/8 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 30 s | ride-through | ride-through at 20 s | 1/1 | 1/28 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 120 s | ride-through | ride-through at 20 s | 1/1 | 1/118 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one zone (bottom) | perm | ride-through | ride-through at 20 s | 1/0 | 1/26314 | 1223 | +0.32/+0.00/-0.00 ; +0.15/+0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 30 s | ride-through | ride-through at 17 s | 1/1 | 1/31 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | 120 s | ride-through | ride-through at 17 s | 1/1 | 1/121 | 1220 | -0.00/-0.00/+0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one zone (bottom) | perm | ride-through | ride-through at 17 s | 1/0 | 1/11840 | 1223 | +0.32/-0.00/-0.00 ; +0.15/+0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | 120 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one zone (bottom) | perm | continues | - | 0/0 | 0/0 | 1268 | +3.19/-0.00/-0.00 ; +2.71/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 30 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | 120 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.00/+0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one zone (bottom) | perm | ride-through | ride-through at 15 s | 1/0 | 1/15 | 1223 | +0.29/+0.00/-0.00 ; +0.14/+0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 30 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | 120 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.00/+0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one zone (bottom) | perm | ride-through | ride-through at 15 s | 1/0 | 1/15 | 1223 | +0.29/+0.00/-0.00 ; +0.14/+0.00/-0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 10 s | continues | - | 0/0 | 1/8 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 30 s | ride-through | ride-through at 20 s | 1/1 | 1/28 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | 120 s | ride-through | ride-through at 20 s | 1/1 | 1/118 | 1220 | -0.00/+0.00/-0.00 ; -0.00/+0.00/-0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one zone (bottom) | perm | ride-through | ride-through at 20 s | 1/0 | 1/11837 | 1223 | +0.32/+0.00/+0.00 ; +0.15/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 30 s | ride-through | ride-through at 17 s | 1/1 | 1/31 | 1219 | +0.02/-0.01/-0.00 ; +0.01/-0.00/-0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | 120 s | ride-through | ride-through at 17 s | 1/1 | 1/121 | 1220 | +0.02/+0.01/+0.01 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one zone (bottom) | perm | ride-through | ride-through at 17 s | 1/0 | 1/541 | 1220 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 1 s | continues | - | 0/0 | 0/0 | 1220 | -0.01/-0.00/+0.00 ; -0.01/-0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 3 s | continues | - | 0/0 | 0/0 | 1220 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 10 s | continues | - | 0/0 | 0/0 | 1225 | +0.00/+0.01/+0.01 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 30 s | continues | - | 0/0 | 0/0 | 1225 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | 120 s | continues | - | 0/0 | 0/0 | 1229 | +0.11/+0.09/+0.09 ; +0.06/+0.05/+0.05 |  |
| 6 | peak hold (60 s in) | step -50 C | one zone (bottom) | perm | continues | - | 0/0 | 0/0 | 1259 | +1.15/+0.23/+0.23 ; +0.42/+0.12/+0.12 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 30 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | 120 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.01/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one zone (bottom) | perm | ride-through | ride-through at 15 s | 1/0 | 1/15 | 1220 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 30 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | 120 s | ride-through | ride-through at 15 s | 1/1 | 1/15 | 1220 | +0.01/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one zone (bottom) | perm | ride-through | ride-through at 15 s | 1/0 | 1/15 | 1220 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 10 s | continues | - | 0/0 | 1/8 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 30 s | ride-through | ride-through at 20 s | 1/1 | 1/28 | 1219 | +0.01/-0.01/-0.01 ; +0.00/-0.00/-0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | 120 s | ride-through | ride-through at 20 s | 1/1 | 1/118 | 1220 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one zone (bottom) | perm | ride-through | ride-through at 20 s | 1/0 | 1/538 | 1220 | +0.02/-0.00/+0.00 ; +0.01/-0.00/+0.00 |  |
| 6 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1220 | - | |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/31 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/121 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/3617 | 300 | run aborted |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; -0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/2 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1/2 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1/2 | 1220 | -0.00/+0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | J7 zone (mid) | perm | continues | - | 0/0 | 1/2 | 1269 | +0.00/+3.19/+0.00 ; +0.00/+2.51/+0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1/15 | 1220 | -0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1/15 | 1220 | +0.01/+0.01/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 614 s | 0/0 | 1/15 | 394 | run aborted |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 30 s | continues | - | 0/0 | 1/15 | 1220 | -0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | 120 s | continues | - | 0/0 | 1/15 | 1220 | +0.01/+0.01/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 614 s | 0/0 | 1/15 | 394 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/8 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/28 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/118 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/3617 | 300 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/31 | 900 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/121 | 900 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/3617 | 900 | run aborted |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | J7 zone (mid) | perm | continues | - | 0/0 | 0/0 | 1269 | +0.00/+3.19/-0.00 ; +0.00/+2.51/-0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1/15 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1/15 | 1220 | +0.01/+0.01/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 614 s | 0/0 | 1/15 | 961 | run aborted |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 30 s | continues | - | 0/0 | 1/15 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | 120 s | continues | - | 0/0 | 1/15 | 1220 | +0.01/+0.01/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 614 s | 0/0 | 1/15 | 961 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/8 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/28 | 900 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/118 | 900 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/3617 | 900 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/31 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/121 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/3617 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 0/0 | 1219 | -0.00/-0.02/+0.00 ; +0.00/-0.01/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/-0.02/+0.00 ; +0.00/-0.01/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 0/0 | 1228 | +0.01/+0.00/+0.01 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 0/0 | 1228 | +0.02/+0.01/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 0/0 | 1232 | +0.09/+0.11/+0.09 ; +0.05/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | step -50 C | J7 zone (mid) | perm | continues | - | 0/0 | 0/0 | 1258 | +0.20/+1.10/+0.20 ; +0.10/+0.35/+0.10 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 30 s | continues | - | 0/0 | 1/15 | 1218 | +0.01/-0.01/+0.01 ; +0.01/-0.00/+0.01 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | 120 s | continues | - | 0/0 | 1/15 | 1229 | +0.08/+0.07/+0.08 ; +0.04/+0.04/+0.04 |  |
| 6 | peak hold (60 s in) | step -200 C | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 614 s | 0/0 | 1/15 | 1255 | run aborted |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 1 s | continues | - | 0/0 | 1/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 3 s | continues | - | 0/0 | 1/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 30 s | continues | - | 0/0 | 1/15 | 1218 | +0.01/-0.01/+0.01 ; +0.01/-0.00/+0.01 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | 120 s | continues | - | 0/0 | 1/15 | 1229 | +0.08/+0.07/+0.08 ; +0.04/+0.04/+0.04 |  |
| 6 | peak hold (60 s in) | to ambient | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 614 s | 0/0 | 1/15 | 1255 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 10 s | continues | - | 0/0 | 1/8 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 30 s | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/28 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | 120 s | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/118 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/3617 | 1209 | run aborted |  |
| 6 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1220 | - | |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 1 s | continues | - | 0/0 | 3/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 3 s | continues | - | 0/0 | 3/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 10 s | continues | - | 0/0 | 3/11 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/31 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/121 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/3617 | 300 | run aborted |  |
| 6 | 300 C ramp | step -50 C | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | all zones | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | all zones | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -50 C | all zones | 120 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -50 C | all zones | perm | continues | - | 0/0 | 0/0 | 1269 | +3.20/+3.19/+3.19 ; +2.71/+2.51/+2.51 |  |
| 6 | 300 C ramp | step -200 C | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | all zones | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | all zones | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | step -200 C | all zones | 120 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | step -200 C | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 400 | run aborted |  |
| 6 | 300 C ramp | to ambient | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | all zones | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/+0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | all zones | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 300 C ramp | to ambient | all zones | 120 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 300 C ramp | to ambient | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 400 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 10 s | continues | - | 0/0 | 3/8 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/28 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/118 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/3617 | 300 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 1 s | continues | - | 0/0 | 3/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 3 s | continues | - | 0/0 | 3/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 10 s | continues | - | 0/0 | 3/11 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/31 | 900 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/121 | 900 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/3617 | 900 | run aborted |  |
| 6 | 900 C ramp | step -50 C | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | all zones | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | all zones | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -50 C | all zones | 120 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -50 C | all zones | perm | continues | - | 0/0 | 0/0 | 1269 | +3.20/+3.20/+3.20 ; +2.71/+2.51/+2.52 |  |
| 6 | 900 C ramp | step -200 C | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | all zones | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | all zones | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | step -200 C | all zones | 120 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | step -200 C | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 964 | run aborted |  |
| 6 | 900 C ramp | to ambient | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/+0.00 ; +0.00/-0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | all zones | 10 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | all zones | 30 s | continues | - | 0/0 | 0/0 | 1220 | +0.02/+0.02/+0.02 ; +0.01/+0.01/+0.01 |  |
| 6 | 900 C ramp | to ambient | all zones | 120 s | continues | - | 0/0 | 0/0 | 1220 | -0.00/-0.00/-0.00 ; +0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | to ambient | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 964 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 10 s | continues | - | 0/0 | 3/8 | 1220 | -0.00/-0.00/-0.00 ; -0.00/-0.00/-0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/28 | 900 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/118 | 900 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/3617 | 900 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 1 s | continues | - | 0/0 | 3/2 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 3 s | continues | - | 0/0 | 3/4 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 10 s | continues | - | 0/0 | 3/11 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/31 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/121 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/3617 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 1 s | continues | - | 0/0 | 0/0 | 1219 | -0.01/-0.02/-0.01 ; -0.01/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 3 s | continues | - | 0/0 | 0/0 | 1218 | -0.01/-0.02/-0.01 ; -0.00/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 10 s | continues | - | 0/0 | 0/0 | 1228 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 30 s | continues | - | 0/0 | 0/0 | 1228 | +0.02/+0.01/+0.01 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | 120 s | continues | - | 0/0 | 0/0 | 1233 | +0.11/+0.11/+0.10 ; +0.06/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | step -50 C | all zones | perm | FAULT | ESP G1 heating failed z2 at 860 s | 0/0 | 0/0 | 1267 | run aborted |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 1 s | continues | - | 0/0 | 0/0 | 1219 | -0.01/-0.02/-0.01 ; -0.01/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 3 s | continues | - | 0/0 | 0/0 | 1218 | -0.01/-0.02/-0.01 ; -0.00/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 10 s | continues | - | 0/0 | 0/0 | 1228 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 30 s | continues | - | 0/0 | 0/0 | 1228 | +0.02/+0.01/+0.01 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | 120 s | continues | - | 0/0 | 0/0 | 1233 | +0.11/+0.11/+0.09 ; +0.06/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | step -200 C | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 1260 | run aborted |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 1 s | continues | - | 0/0 | 0/0 | 1219 | -0.01/-0.02/-0.01 ; -0.01/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 3 s | continues | - | 0/0 | 0/0 | 1218 | -0.01/-0.02/-0.01 ; -0.00/-0.01/-0.00 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 10 s | continues | - | 0/0 | 0/0 | 1228 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 30 s | continues | - | 0/0 | 0/0 | 1228 | +0.02/+0.01/+0.01 ; +0.01/+0.01/+0.01 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | 120 s | continues | - | 0/0 | 0/0 | 1233 | +0.11/+0.11/+0.09 ; +0.06/+0.06/+0.05 |  |
| 6 | peak hold (60 s in) | to ambient | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 1260 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 1 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 3 s | continues | - | 0/0 | 0/0 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 10 s | continues | - | 0/0 | 3/8 | 1220 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 30 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/28 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | 120 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/118 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/3617 | 1209 | run aborted |  |
| 6 | undisturbed (one-zone kiln) | - | - | - | completes | - | 0/0 | 1218 | - | |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 1 s | continues | - | 0/0 | 1/2 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 3 s | continues | - | 0/0 | 1/4 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 10 s | continues | - | 0/0 | 1/11 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/31 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/121 | 300 | run aborted |  |
| 6 | 300 C ramp | invalid (open circuit) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/3617 | 300 | run aborted |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -50 C | one-zone kiln | perm | continues | - | 0/0 | 0/0 | 1268 | +3.19/+0.00/+0.00 ; +2.70/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | step -200 C | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 396 | run aborted |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1219 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | to ambient | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 396 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 10 s | continues | - | 0/0 | 1/8 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/28 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/118 | 300 | run aborted |  |
| 6 | 300 C ramp | stale (3 s held, then invalid) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/3617 | 300 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 1 s | continues | - | 0/0 | 1/2 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 3 s | continues | - | 0/0 | 1/4 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 10 s | continues | - | 0/0 | 1/11 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/31 | 901 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/121 | 901 | run aborted |  |
| 6 | 900 C ramp | invalid (open circuit) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/3617 | 901 | run aborted |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -50 C | one-zone kiln | perm | continues | - | 0/0 | 0/0 | 1268 | +3.19/+0.00/+0.00 ; +2.71/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | step -200 C | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 964 | run aborted |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1218 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1218 | -0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | to ambient | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 964 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 10 s | continues | - | 0/0 | 1/8 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/28 | 901 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/118 | 901 | run aborted |  |
| 6 | 900 C ramp | stale (3 s held, then invalid) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/3617 | 901 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 1 s | continues | - | 0/0 | 1/2 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 3 s | continues | - | 0/0 | 1/4 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 10 s | continues | - | 0/0 | 1/11 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/31 | 1208 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/121 | 1208 | run aborted |  |
| 6 | peak hold (60 s in) | invalid (open circuit) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/3617 | 1208 | run aborted |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1225 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1225 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1230 | +0.11/+0.00/+0.00 ; +0.06/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -50 C | one-zone kiln | perm | FAULT | ESP G1 heating failed z0 at 800 s | 0/0 | 0/0 | 1259 | +1.14/+0.00/+0.00 ; +0.41/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1225 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1225 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1230 | +0.11/+0.00/+0.00 ; +0.06/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | step -200 C | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 1258 | run aborted |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1217 | -0.01/+0.00/+0.00 ; -0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 10 s | continues | - | 0/0 | 0/0 | 1225 | +0.00/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 30 s | continues | - | 0/0 | 0/0 | 1225 | +0.02/+0.00/+0.00 ; +0.01/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | 120 s | continues | - | 0/0 | 0/0 | 1230 | +0.11/+0.00/+0.00 ; +0.06/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | to ambient | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 1258 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 1 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 3 s | continues | - | 0/0 | 0/0 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 10 s | continues | - | 0/0 | 1/8 | 1218 | +0.00/+0.00/+0.00 ; +0.00/+0.00/+0.00 |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 30 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/28 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | 120 s | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/118 | 1209 | run aborted |  |
| 6 | peak hold (60 s in) | stale (3 s held, then invalid) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/3617 | 1209 | run aborted |  |
| 10 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1282 | - | |
| 10 | 1250 C | invalid (open circuit) | one zone (bottom) | perm | ride-through | ride-through at 17 s | 1/0 | 1/2432 | 1283 | +0.09/+0.00/-0.00 ; +0.04/+0.00/-0.00 |  |
| 10 | 1250 C | step -50 C | one zone (bottom) | perm | FAULT | ESP G1 heating failed z0 at 871 s | 0/0 | 0/0 | 1300 | run aborted |  |
| 10 | 1250 C | step -200 C | one zone (bottom) | perm | ride-through | ride-through at 15 s | 1/0 | 1/15 | 1283 | +0.08/-0.00/-0.00 ; +0.04/-0.00/-0.00 |  |
| 10 | 1250 C | to ambient | one zone (bottom) | perm | ride-through | ride-through at 15 s | 1/0 | 1/15 | 1283 | +0.08/-0.00/-0.00 ; +0.04/-0.00/-0.00 |  |
| 10 | 1250 C | stale (3 s held, then invalid) | one zone (bottom) | perm | ride-through | ride-through at 20 s | 1/0 | 1/2429 | 1284 | +0.12/+0.00/-0.00 ; +0.06/+0.00/+0.00 |  |
| 10 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1282 | - | |
| 10 | 1250 C | invalid (open circuit) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 17 s | 0/0 | 1/3617 | 1250 | run aborted |  |
| 10 | 1250 C | step -50 C | J7 zone (mid) | perm | FAULT | ESP G1 heating failed z1 at 870 s | 0/0 | 0/0 | 1298 | run aborted |  |
| 10 | 1250 C | step -200 C | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 614 s | 0/0 | 1/15 | 1285 | run aborted |  |
| 10 | 1250 C | to ambient | J7 zone (mid) | perm | FAULT | ESP G4 drift z1 at 614 s | 0/0 | 1/15 | 1285 | run aborted |  |
| 10 | 1250 C | stale (3 s held, then invalid) | J7 zone (mid) | perm | FAULT | ESP G7 sensor invalid z1 at 20 s | 0/0 | 1/3617 | 1250 | run aborted |  |
| 10 | undisturbed (three zones) | - | - | - | completes | - | 0/0 | 1282 | - | |
| 10 | 1250 C | invalid (open circuit) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 3/3617 | 1250 | run aborted |  |
| 10 | 1250 C | step -50 C | all zones | perm | FAULT | ESP G1 heating failed z2 at 815 s | 0/0 | 0/0 | 1298 | run aborted |  |
| 10 | 1250 C | step -200 C | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 1287 | run aborted |  |
| 10 | 1250 C | to ambient | all zones | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 1287 | run aborted |  |
| 10 | 1250 C | stale (3 s held, then invalid) | all zones | perm | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 3/3617 | 1250 | run aborted |  |
| 10 | undisturbed (one-zone kiln) | - | - | - | completes | - | 0/0 | 1281 | - | |
| 10 | 1250 C | invalid (open circuit) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 17 s | 0/0 | 1/3617 | 1251 | run aborted |  |
| 10 | 1250 C | step -50 C | one-zone kiln | perm | FAULT | Pico S1 abs max z-1 at 855 s | 0/0 | 0/0 | 1301 | run aborted |  |
| 10 | 1250 C | step -200 C | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 1287 | run aborted |  |
| 10 | 1250 C | to ambient | one-zone kiln | perm | FAULT | ESP G4 drift z0 at 600 s | 0/0 | 0/0 | 1287 | run aborted |  |
| 10 | 1250 C | stale (3 s held, then invalid) | one-zone kiln | perm | FAULT | ESP G7 sensor invalid z0 at 20 s | 0/0 | 1/3617 | 1251 | run aborted |  |

## After: legitimate falls (hold episodes and ride-through entries added) and the safety processor alone (unchanged, the Pico does not use the hold)

## tcdrop: how fast does a legitimate reading fall (tube tau 60, cone 10 schedule)

| event | at (C) | natural cool rate (C/min) | worst fall 1 s (C) | 5 s | 30 s | 120 s | equivalent C/min over 30 s | hold episodes | ride-through entries |
|---|---|---|---|---|---|---|---|---|---|
| K4 open (heat cut) | 300 | 1.3 | 0.3 | 0.5 | 1.3 | 4.2 | 2.6 | 0 | 0 |
| K4 open (heat cut) | 900 | 4.0 | 0.6 | 1.9 | 9.5 | 26.6 | 18.9 | 0 | 0 |
| K4 open (heat cut) | 1250 | 5.7 | 0.8 | 3.2 | 17.1 | 41.5 | 34.2 | 0 | 0 |
| lid open, +20 W/C per zone | 300 | 1.3 | 0.5 | 1.4 | 6.8 | 24.0 | 13.5 | 0 | 0 |
| lid open, +20 W/C per zone | 900 | 4.0 | 2.5 | 12.0 | 67.0 | 186.5 | 134.0 | 0 | 0 |
| lid open, +20 W/C per zone | 1250 | 5.7 | 4.8 | 22.8 | 124.3 | 290.7 | 248.5 | 0 | 0 |
| lid open, +100 W/C per zone | 300 | 1.3 | 0.7 | 2.6 | 14.1 | 52.1 | 28.2 | 0 | 0 |
| lid open, +100 W/C per zone | 900 | 4.0 | 5.2 | 25.1 | 142.1 | 378.5 | 284.2 | 0 | 0 |
| lid open, +100 W/C per zone | 1250 | 5.7 | 11.3 | 55.6 | 293.6 | 633.7 | 587.3 | 0 | 0 |
| lid open, +400 W/C per zone | 300 | 1.3 | 0.8 | 3.1 | 16.9 | 63.6 | 33.8 | 0 | 0 |
| lid open, +400 W/C per zone | 900 | 4.0 | 6.4 | 31.3 | 172.8 | 438.0 | 345.7 | 0 | 0 |
| lid open, +400 W/C per zone | 1250 | 5.7 | 15.4 | 75.4 | 372.2 | 742.4 | 744.5 | 0 | 0 |

## tcdrop: the safety processor alone (real safety_guards.c at 1 Hz), own thermocouple J7 disturbed for d seconds, then restored

| J7 is | disturbance | at (C) | d (s) | S5 warn after (s) | trip | S8 on return | S12 warn |
|---|---|---|---|---|---|---|---|
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 1 | - | S11 frozen at 301 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 3 | - | S11 frozen at 303 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 5 | - | S11 frozen at 305 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 10 | 9 | S11 frozen at 310 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 30 | 9 | S11 frozen at 330 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 59 | 9 | S11 frozen at 359 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 61 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 900 | 120 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 1 | - | S11 frozen at 301 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 3 | - | S11 frozen at 303 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 5 | - | S11 frozen at 305 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 10 | 9 | S11 frozen at 310 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 30 | 9 | S11 frozen at 330 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 59 | 9 | S11 frozen at 359 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 61 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | open circuit (OPEN bit) | 1250 | 120 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 1 | - | S11 frozen at 301 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 3 | - | S11 frozen at 303 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 5 | - | S11 frozen at 305 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 10 | 9 | S11 frozen at 310 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 30 | 9 | S11 frozen at 330 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 59 | 9 | S11 frozen at 359 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 61 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 900 | 120 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 1 | - | S11 frozen at 301 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 3 | - | S11 frozen at 303 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 5 | - | S11 frozen at 305 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 10 | 9 | S11 frozen at 310 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 30 | 9 | S11 frozen at 330 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 59 | 9 | S11 frozen at 359 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 61 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | stale (invalid, no fault bit) | 1250 | 120 | 9 | S5 sensor at 59 s | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 1 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 3 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 5 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 10 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 30 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 59 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 61 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 900 | 120 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 1 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 3 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 5 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 10 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 30 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 59 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 61 | - | none | no | no |
| zone Mid (owner kiln) | step -50 C | 1250 | 120 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 1 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 3 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 5 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 10 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 30 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 59 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 61 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 900 | 120 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 1 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 3 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 5 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 10 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 30 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 59 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 61 | - | none | no | no |
| zone Mid (owner kiln) | step -200 C | 1250 | 120 | - | none | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 1 | - | S11 frozen at 301 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 3 | - | S11 frozen at 303 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 5 | - | S11 frozen at 305 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 10 | 9 | S11 frozen at 310 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 30 | 9 | S11 frozen at 330 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 59 | 9 | S11 frozen at 359 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 61 | 9 | S11 frozen at 361 s | no | no |
| separate TC | open circuit (OPEN bit) | 900 | 120 | 9 | S11 frozen at 420 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 1 | - | S11 frozen at 301 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 3 | - | S11 frozen at 303 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 5 | - | S11 frozen at 305 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 10 | 9 | S11 frozen at 310 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 30 | 9 | S11 frozen at 330 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 59 | 9 | S11 frozen at 359 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 61 | 9 | S11 frozen at 361 s | no | no |
| separate TC | open circuit (OPEN bit) | 1250 | 120 | 9 | S11 frozen at 420 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 1 | - | S11 frozen at 301 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 3 | - | S11 frozen at 303 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 5 | - | S11 frozen at 305 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 10 | 9 | S11 frozen at 310 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 30 | 9 | S11 frozen at 330 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 59 | 9 | S11 frozen at 359 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 61 | 9 | S5 sensor at 59 s | no | no |
| separate TC | stale (invalid, no fault bit) | 900 | 120 | 9 | S5 sensor at 59 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 1 | - | S11 frozen at 301 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 3 | - | S11 frozen at 303 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 5 | - | S11 frozen at 305 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 10 | 9 | S11 frozen at 310 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 30 | 9 | S11 frozen at 330 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 59 | 9 | S11 frozen at 359 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 61 | 9 | S5 sensor at 59 s | no | no |
| separate TC | stale (invalid, no fault bit) | 1250 | 120 | 9 | S5 sensor at 59 s | no | no |
| separate TC | step -50 C | 900 | 1 | - | none | no | no |
| separate TC | step -50 C | 900 | 3 | - | none | no | no |
| separate TC | step -50 C | 900 | 5 | - | none | no | no |
| separate TC | step -50 C | 900 | 10 | - | none | no | no |
| separate TC | step -50 C | 900 | 30 | - | none | no | no |
| separate TC | step -50 C | 900 | 59 | - | none | no | no |
| separate TC | step -50 C | 900 | 61 | - | none | no | no |
| separate TC | step -50 C | 900 | 120 | - | none | no | no |
| separate TC | step -50 C | 1250 | 1 | - | none | no | no |
| separate TC | step -50 C | 1250 | 3 | - | none | no | no |
| separate TC | step -50 C | 1250 | 5 | - | none | no | no |
| separate TC | step -50 C | 1250 | 10 | - | none | no | no |
| separate TC | step -50 C | 1250 | 30 | - | none | no | no |
| separate TC | step -50 C | 1250 | 59 | - | none | no | no |
| separate TC | step -50 C | 1250 | 61 | - | none | no | no |
| separate TC | step -50 C | 1250 | 120 | - | none | no | no |
| separate TC | step -200 C | 900 | 1 | - | none | no | no |
| separate TC | step -200 C | 900 | 3 | - | none | no | no |
| separate TC | step -200 C | 900 | 5 | - | none | no | no |
| separate TC | step -200 C | 900 | 10 | - | none | no | no |
| separate TC | step -200 C | 900 | 30 | - | none | no | no |
| separate TC | step -200 C | 900 | 59 | - | none | no | no |
| separate TC | step -200 C | 900 | 61 | - | none | no | no |
| separate TC | step -200 C | 900 | 120 | - | none | no | no |
| separate TC | step -200 C | 1250 | 1 | - | none | no | no |
| separate TC | step -200 C | 1250 | 3 | - | none | no | no |
| separate TC | step -200 C | 1250 | 5 | - | none | no | no |
| separate TC | step -200 C | 1250 | 10 | - | none | no | no |
| separate TC | step -200 C | 1250 | 30 | - | none | no | no |
| separate TC | step -200 C | 1250 | 59 | - | none | no | no |
| separate TC | step -200 C | 1250 | 61 | - | none | no | no |
| separate TC | step -200 C | 1250 | 120 | - | none | no | no |


The "S11 frozen at 300+d s" rows of the safety-processor table are a harness artifact: the micro-study holds a constant synthetic temperature. S5 warns at 9 s, trips at 59 s of continuous bad reads.
