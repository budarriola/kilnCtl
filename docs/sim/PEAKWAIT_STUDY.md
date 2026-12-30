# Peak hold wait study (package peakwait / peakmeas / peakfix, 2026-12-21)

Why: at the dwell on the profile's highest target of a cone firing the hold timer counts only on ticks where every driving zone reads within 3 C of the setpoint. With autotune gains the relay ripple (3 to 5 C) stops it on more than half of the seconds, a 600 s hold takes about 1650 s at the peak, and cone 6 / cone 10 firings with a 10-minute hold end +0.64 to +0.96 cone over-fired. Sections 1 to 5 and 6.2 of the original study (the ripple measurement and the candidate list) are not in the repository history; the sections below are the measurements that were kept (6.1, 6.3, 7) and the as-built record.

## 6. Package peakmeas (2026-12-21): L1(10) and H on the real-executor harness
Base: the real-executor harness (loss model K(T), max ramp gate lifted with `RX_MAX_RAMP=500`, as before), switches ported on top. Plants and gains: the `RXPLANT` / `RXZ` / `RXPROF` files of `KILN_TUBE_PART=rehearse` (docs/sim/REALEXEC_HARNESS.md), one per plant variant and capacity.
Candidates: H = `bn:0.98`; L1(10) = `l:10` (now applied on EVERY dwell, not only the peak: per dwell, once the gate has not waited once, the timer advances on waiting ticks while no reading is more than 10 C below the setpoint);
LH = `l:10+bn:0.98`. New fault switches: `RX_FAULT=open` (NaN reading with the OPEN status on the fault zone, for `RX_FAULT_DUR` s) and `RX_FAULT_PEAK=<s>` (inject that many seconds after the peak dwell starts, instead of at `RX_FAULT_AT` C).

### 6.1 Item 1: 14 rehearsal profiles x 6 plants (84 rows per variant; 8 trip rows in every variant: BRTF6 slow x1 / nom, fast, slow x1.5; C10COOL and C10RPL slow x1 / x1.5, the same guard)
| variant | rows outside +/-0.35 (no trip rows) | pulled in vs base | pushed out | new trips | mean hours vs base |
|---|---|---|---|---|---|
| base | 20 | - | - | - | - |
| H | 11 | 9 | 0 | 0 | -0.035 |
| L1(10) | 15 | 5 | 0 | 0 | -0.043 |
| L1(10)+H | 11 | 9 | 0 | 0 | -0.057 |
Rows outside for base (signed bot/mid/top): plain04 nom x1 +0.32 +0.38 +0.33; plain04 fast x1 +0.35 +0.42 +0.37; plain6 slow x1 +0.16 +0.26 -0.37; plain6 slow x1.5 -0.29 +0.26 -0.57; plain10 slow x1 +0.23 +0.29 -0.63;
plain10 fast x1.5 +0.34 +0.36 +0.35; plain10 slow x1.5 +0.21 +0.28 -0.59; BRTF6 fast x1 +0.55 +0.61 +0.56; BRTS6 slow x1 -0.09 +0.09 -0.64; BRTS6 slow x1.5 -0.49 +0.24 -0.79; C6PLST slow x1.5 -0.38 +0.26 -0.50;
C10COOL fast x1.5 +0.33 +0.36 +0.34; h10c6 nom x1 +0.64 +0.65 +0.64; h10c6 fast x1 +0.74 +0.77 +0.75; h10c6 slow x1.5 -0.33 +0.25 -0.63; h10c10 nom x1 +0.74 +0.75 +0.73; h10c10 fast x1 +0.86 +0.89 +0.87;
h10c10 slow x1 +0.24 +0.29 -0.62; h10c10 fast x1.5 +0.35 +0.39 +0.36; h10c10 slow x1.5 +0.22 +0.28 -0.58.
L1(10)+H leaves 11: plain6 slow x1, plain6 slow x1.5, plain10 slow x1 and x1.5, BRTS6 slow x1 and x1.5, C6PLST slow x1.5, C10COOL fast x1.5 (+0.33 +0.36 +0.34), h10c6 slow x1.5, h10c10 slow x1 and x1.5 (all slow-plant lead-cap rows plus C10COOL fast x1.5, unchanged from base).
No row got worse by more than 0.03 cone on any zone under L1(10)+H, so L1(10)+H pushes no row out and adds no trip. L1(10) alone does not pull plain04 nom/fast x1, BRTF6 fast x1, plain10 fast x1.5 (H does).

### 6.3 Item 3: fault rows, top zone, h10 cone 6 and cone 10 x 6 plants, base vs L1(10)+H
| fault | base | L1(10)+H |
|---|---|---|
| dead element at 600 C | trips on all 12 rows, G1 or G4 zone 0 | the same 12 trips; detection time after injection changes by at most +44 s (c10 nom x1.5: base G1 at +885 s, LH G4 at +929 s); no row finishes |
| dead element 120 s into the peak dwell | trips on 11 rows (G4 zone 0, 590 to 720 s after injection); c10 slow x1.5 never injects (hold ends first) | identical trip times on the c6 rows, c10 rows 0 to 1 s apart; the same 11 trips; same one non-injected row |
| -200 C reading step on top at 600 C | no trip on any row (all finish; top cone +2.8 to +6.6 over-fired, slow plants -0.2 to -1.3) | identical: no trip, same cones; not new |
| open circuit on top, 120 s into the peak dwell, 300 s long | no trip on any row; finishes | no trip; finishes, but see below |
Open-circuit rows, true cone bot/mid/top, base -> LH: c6 nom x1 +0.11 +0.14 +0.17 -> -0.22 -0.19 -0.24; c6 fast x1 +0.44 +0.47 +0.60 -> -0.17 -0.13 -0.07; c6 slow x1 +0.22 +0.25 -0.23 -> -0.17 -0.13 -0.61 (PUSHED OUT, top);
c10 nom x1 +0.13 +0.16 +0.32 -> -0.27 -0.24 -0.20; c10 fast x1 +0.14 +0.18 +0.39 -> -0.28 -0.24 -0.16; c10 fast x1.5 +0.12 +0.15 +0.38 -> -0.05 -0.01 +0.21; others within 0.1 of base.
Attribution (c6 slow x1, 4 variants): H alone = base, L1(10) alone = L1(10)+H: the move is the droop latch; the same row without the fault is unchanged (+0.20 +0.23 -0.24).

## 7. Package peakmeas, part 2: window-mean gate (L2) and mean latch (L3)
Switches: `w[:band]` = L2 (each zone's mean reading over the last 60 s, a 60-entry boxcar = the default relay window, stands in for the instantaneous reading in the gate; stateless; the harness adds +1 to the hold timer on ticks the instantaneous gate blocks but all means are inside the band, and -1 on ticks the instantaneous gate passes but a mean is low);
`v[:margin]` = L3 (the L1 latch, droop test on the window mean, margin 4 C). Per-dwell statistics are printed as `RXDW` lines. An executor can keep the mean with a 60-sample ring or a running sum per zone.

### 7.1 Does L2 remove the ripple stalls (nominal and fast x1 hold-10, peak dwell)
| row | variant | dwell wall s (programmed 600) | timer counting share | seconds with a window mean >3 C low | worst mean deficit | cone b/m/t |
|---|---|---|---|---|---|---|
| nom x1 c6 | base / L2 / L3 / L2+H | 1584 / 718 / 600 / 608 | 38 / 81 / 98 / 78 pct | 117 | 3.6 C | +0.64 +0.65 +0.64 / +0.08 +0.10 +0.09 / -0.01 +0.01 0.00 / -0.01 +0.02 0.00 |
| fast x1 c6 | base / L2 / L3 / L2+H | 1775 / 704 / 601 / 611 | 34 / 83 / 98 / 81 pct | 104 | 3.9 C | +0.74 +0.77 +0.75 / +0.07 +0.10 +0.08 / -0.01 +0.02 0.00 / -0.01 +0.03 +0.01 |
| nom x1 c10 | base / L2 / L3 / L2+H | 1527 / 718 / 600 / 614 | 39 / 81 / 98 / 79 pct | 94 to 126 | 3.5 to 3.9 C | +0.74 +0.75 +0.73 / +0.09 +0.12 +0.09 / -0.02 0.00 -0.02 / -0.01 +0.02 0.00 |
| fast x1 c10 | base / L2 / L3 / L2+H | 1715 / 739 / 678 / 615 | 35 / 80 / 87 / 79 pct | 119 to 143 | 3.8 to 4.1 C | +0.86 +0.89 +0.87 / +0.11 +0.16 +0.13 / +0.05 +0.10 +0.07 / -0.01 +0.04 +0.01 |
Answer: L2 removes most of the stall (wall 1584 to 718 s) but not all. The window mean itself sits more than 3 C low for 94 to 143 s of the dwell, in the arrival transient right after the zones reach the band (worst 3.5 to 4.1 C), so the hold takes about 120 s longer than programmed
and the row keeps +0.07 to +0.16 cone. All six rows stay inside +/-0.35.

### 7.2 Item 2 matrix, 14 profiles x 6 plants
| variant | rows outside +/-0.35 | pulled in | pushed out | new trips | mean hours vs base |
|---|---|---|---|---|---|
| base | 20 | - | - | - | - |
| H | 11 | 9 | 0 | 0 | -0.035 |
| L1(10)+H | 11 | 9 | 0 | 0 | -0.057 |
| L2 | 15 | 5 | 0 | 0 | -0.010 |
| L2+H | 11 | 9 | 0 | 0 | -0.028 |
| L3 (4 C, alone) | 15 | 5 | 0 | 0 | -0.031 |
| L3+H | 11 | 9 | 0 | 0 | -0.046 |
The 11 rows left are the same 11 as in 6.1 for every H variant.

### 7.3 Open-circuit rows, L2+H and L3+H (120 s into the peak dwell, 300 s long; top zone and bottom zone; cone 6 and 10 hold 10; six plants)
No trip in any variant. No row leaves the band that is inside it in base (L2+H and L3+H, top and bottom). Rows move only on the nominal and fast plants (and bottom nom x1.5 for L3+H); slow plants and fast x1.5 c6 are identical to base.
Examples (b/m/t): top c6 nom x1 base +0.11 +0.14 +0.17, L2+H -0.12 -0.09 -0.10, L3+H -0.17 -0.14 -0.17; top c6 fast x1 base +0.44 +0.47 +0.60, L2+H -0.07 -0.03 +0.08, L3+H -0.17 -0.13 -0.07;
bottom c10 nom x1 base +0.65 +0.67 +0.65, L2+H -0.16 -0.15 -0.17, L3+H -0.30 -0.28 -0.30. L2+H stays nearer zero than L3+H on every moved row.
Slow x1 cone 6, top zone, after the reading returns (inject 34300 s, open until 34600 s): during the blind 300 s the timer counts every second (the open zone is not driving). From 34601 s the top zone reads 1203.8 to 1204.6 C against the setpoint 1212.8 (8.2 to 9.0 C low, the kiln short of power, for at least 110 s and beyond) while the other zones read 1211.4 to 1214.3.
Both L2+H and L3+H see a window mean more than their margin (3 / 4 C) low, so the gate waits (gw 1), the timer does not count (L2+H frozen at 241 s; L3+H frozen at 295 s) and the row ends exactly as base (+0.22 +0.25 -0.23). L1(10) counted these seconds (margin 10 > 8.5), which is the -0.61 of 6.3.

### 7.4 Low holds (wall time of the hold dwell, six plants nom / fast / slow x1, nom / fast / slow x1.5; programmed in brackets)
| profile | base | L2 | L3 | L1(10) |
|---|---|---|---|---|
| 60 min at 120 C (DRY6) (3600 s) | 4420 4437 4006 4621 4699 4597 | 4490 4519 4113 4710 4789 4679 | 4379 4432 4006 4621 4699 4577 | 3913 3962 3886 4109 4306 4088 |
| 30 min at 600 C mid-ramp (1800 s; added row LOW600 in `lh_R_*.txt`) | 1991 2214 2054 2165 2515 2115 | 1991 2214 2073 2097 2515 2226 | 1937 2166 1804 2045 2515 2107 | 1594 1650 1629 1739 1768 1846 |
Counting share (base, nom x1): 81 pct at 120 C, 80 pct at 600 C. Drying holds stretch by 11 to 31 pct in base; L2 is 1 to 3 pct worse, L3 changes almost nothing; only the wide L1(10) margin shortens them (but still not to the programmed time on the 120 C row). The low-hold stall is not ripple: the means are low (the zones sit more than 3 to 4 C under the setpoint while the kiln follows a hold of a low temperature).

### 7.5 Slow plants' weak-zone rows (slow x1 and x1.5; plain and hold-10 cone 6 and cone 10)
L2+H and L3+H (and H, L1(10)+H): largest zone move against base 0.00 cone. Over all 14 profiles on the slow plants (non-trip rows) the largest move is 0.21 (L2+H, L3+H) and 0.19 (H) on the low-hold and cooling profiles, not the weak-zone rows.

### 7.6 Dead-element rows (600 C and 120 s into the peak), h10 cone 6 / cone 10, six plants
L2+H: detection after injection later than base by at most 4 s, no guard changes, no row finishes. L3+H: at most 6 s, one guard change (c10 fast x1.5 at 600 C: G4 at 26280 s in base, G1 at 26223 s). No row newly finishes.

## As built (package peakfix, 2026-12-21)

Built: part H only (`exec_hold_heat_end` / `exec_hold_heat_tick`, profile_executor_ramp_assist.c; plan heat work to the end of the peak hold in `wzr_cone_cache_t::f_hold_z`, profile_executor_weak_release.c; the end is ORed into `dwell_done` in profile_executor.c, after `exec_dwell_done`). The hold gate is unchanged: stateless, on the instantaneous reading. Part L (the 10 C latch, then the window-mean gate and latch variants) was dropped by ruling: a ripple filter gave the same rows and costs a 60-sample ring per zone.

Qualifies: the dwell of the last ZONE_RAMP segment at the profile's highest target, when `witness_select_cone_set` finds a cone set over the ZONE_RAMP schedule, the segment has no witness record, the run is not an autotune run, and the weak-zone rule has neither released nor seen a candidate zone this run (`wzr.rel_mask == 0` and `wzr_cand_seen == 0`: the rule and the time end decide those holds, so leads may go to +0.30 cone and the laggard ends less short). The coldest driving zone (active, not faulted, not riding through, driving the run, not weak-released) must have 0.98 of the plan's heat work to the end of the hold. An ACTIVE zone with invalid readings stops accumulating, so it lags and the time end applies; a zone in ride-through or faulted is excluded and the other zones decide. Does not qualify (the old behaviour, ripple stretch included): peaks below the cone chart (a low-temperature hold, for example 120 C or 600 C), witness-set firings, autotune runs, every dwell that is not the peak dwell.

Guards against a short hold on a slow kiln (review round, owner ruling): the real ramp is counted while the plan assumes the planned rate, so on a kiln slower than plan the zones reach the peak with the plan's heat work already counted. (a) The heat-work end may fire only after every driving zone has arrived once in this dwell (the arrival band, latched per dwell; cleared at dwell entry, a live edit, a pause and run start). (b) And only after `HOLD_HEAT_FLOOR_PCT` = 75 percent of the programmed hold has passed in wall time since that first arrival. The time end is unchanged and stays the bound. (c) When the hold ends this way the run keeps the seconds from the first arrival (`s_exec.hh_end_s`, status accessor `hold_heat_end_s` inside `weak_release`), and the main page shows one line: "Peak hold ended after N min: the planned heat-work was reached."

**Amendment ARRGATE (coordinator 2026-12-28, owner to confirm; `docs/sim/ARRGATE_STUDY.md`): guard (a) is relaxed, openly, for one case.** While the arrival gate WAITS on the peak dwell (a zone is more than the band under the peak), the hold may end on the MEDIAN driving zone (the (n+1)/2-th: 2 of 3, the first of 2, the only zone of 1) instead of every zone, and the 75 percent floor of guard (b) is kept but counted from the median zone's arrival, not from the arrival of the last zone. It is bounded: the floor stops counting when the median zone is 0.20 cone over the plan's heat work (`HOLD_HEAT_OVER_CONE`). The end also needs an equal miss: the hottest zone is at least as far over the plan as the coldest is short, or at +0.30 cone over (the weak-zone rule's own lead limit). Why: the first ARRGATE build ended the hold the moment the median zone had the plan's heat work, which shrank holds to nothing on slow kilns (the review's rows: 10 min hold ended after 1 s, 30 min hold 4.5 C low). With the floor and the bound the owner's 75 percent stays for every kiln whose median zone is at the plan, and a kiln that is already over cooks no longer. Rows that the plain gate used to hold for an hour no longer add that hour on top of the programmed hold. The owner's ruling about a hold that must not shrink to nothing is therefore kept in its words (75 percent of the programmed hold) but its trigger (every zone arrived) is replaced by the median zone's arrival; the owner should confirm that.

Measured on the real executor (harness sim_realexec, landed as 6c133fc80; six plants x the 14 table-B profiles of REHEARSAL_2026-12-21.md, `RX_MAX_RAMP=500`, gains of the dev mirror's rehearse files, zone order bottom / mid / top, true sensor node scored against the plan; dev = the same harness without part H):

| floor | rows outside +/-0.35 (of 84) | pushed out | new trips | nom x1 h10 cone 6 ; cone 10 (b/m/t) | fast x1 h10 cone 6 ; cone 10 (b/m/t) |
|---|---|---|---|---|---|
| dev | 28 (20 without the 8 trip rows) | 0 | 0 | +0.64 / +0.65 / +0.64 ; +0.74 / +0.75 / +0.73 | +0.74 / +0.77 / +0.75 ; +0.86 / +0.89 / +0.87 |
| floor 0 | 24 (16 without the 8 trip rows) | 0 | 0 | -0.01 / +0.02 / +0.00 ; -0.01 / +0.02 / +0.00 | +0.74 / +0.77 / +0.75 ; -0.01 / +0.04 / +0.01 |
| floor 25 | 24 (16 without the 8 trip rows) | 0 | 0 | -0.01 / +0.02 / +0.00 ; -0.01 / +0.02 / +0.00 | +0.74 / +0.77 / +0.75 ; -0.01 / +0.04 / +0.01 |
| floor 50 | 24 (16 without the 8 trip rows) | 0 | 0 | -0.01 / +0.02 / +0.00 ; -0.01 / +0.02 / +0.00 | +0.74 / +0.77 / +0.75 ; -0.01 / +0.04 / +0.01 |
| floor 75 | 24 (16 without the 8 trip rows) | 0 | 0 | +0.02 / +0.05 / +0.03 ; +0.03 / +0.05 / +0.04 | +0.74 / +0.77 / +0.75 ; +0.09 / +0.13 / +0.10 |

Choice: 75, the largest floor that pushes no row out and adds no trip. The same 84 rows give identical results at floors 0, 25 and 50 (the heat-work end, not the floor, is the later of the two on every row that ends this way); 75 moves only the rows that end on heat work, by at most +0.13 cone (fast x1 h10 cone 10).

Effect of the weak-zone exclusion: without it (the first version of this commit) 18 rows were outside against 24 now. The rows lost are those on which the weak-zone rule saw a candidate zone during the ramp: the hold-0 rows on the nominal and fast plants, fast x1 h10 cone 6 (+0.74 / +0.77 / +0.75 again), and the fast x1.5 cone 10 / C10COOL rows. Excluding only `rel_mask` (a release, not a candidate) gave 23 rows outside: nearly the same, because the same rows have a release.

Peak dwell wall time (programmed 600 s; sampled every 30 s, +/-30 s): nominal x1 h10 cone 6 dev 1560 s, peakfix 630 s; cone 10 1500 s, 630 s. Fast x1 cone 6 1770 s, 1770 s (the weak-zone exclusion); cone 10 1710 s, 720 s.

Schedule slower than plan (nominal plant, h10 cone 6 with the last ramp at 100 and at 150 C/h instead of 60; the plant stops keeping up from about 170 C/h; scored in the frame of the 60 C/h plan, so only the hours and the hold are comparable): at 150 C/h part H does not act (a weak-zone candidate was seen): hours identical to dev. At 100 C/h dev 8.656 h and a dwell of 960 s; peakfix with floors 0, 25 and 50 8.566 h and 630 s, with floor 75 8.596 h and 750 s (the zones arrived about 480 s into the dwell; the shortening of the programmed hold after arrival is limited to a quarter of it by the floor). At 300 C/h (the weak-zone rule releases): identical to dev.

Fault rows: dead element on the top zone at true 600 C, h10 cone 6 and cone 10, six plants (12 rows): first trip, guard and time identical to dev (floor 75), all FAULTED. Not run: an open-circuit reading (the harness has no switch for it) and the tcstep row.

Self-check pin moved: c6h10 (fixed gains, no model) 9.144 h, cone +0.04 / +0.03 / +0.02 to 9.134 h, +0.01 / +0.00 / +0.00 (the other three pinned rows unchanged); unchanged by the floor.

Cost: the first call after a schedule change builds the plan (schedule, `witness_select_cone_set`, forecasts): 0.5 ms on the host, in the executor tick under the executor lock, once per dwell after the floor (a hit costs far less); the weak-zone rule does the same call on its own ticks. Not moved out of the tick.

Rows outside +/-0.35 on either side (dev -> peakfix, floor 75):

| plant | profile | hours dev / peakfix | cone b/m/t dev | cone b/m/t peakfix | trips dev / peakfix |
|---|---|---|---|---|---|
| nom x1 | plain cone 04 | 8.773 / 8.773 | +0.32 / +0.38 / +0.33 | +0.32 / +0.38 / +0.33 | 0 / 0 |
| nom x1 | h10 cone 6 | 9.491 / 9.231 | +0.64 / +0.65 / +0.64 | +0.02 / +0.05 / +0.03 | 0 / 0 |
| nom x1 | h10 cone 10 | 15.025 / 14.781 | +0.74 / +0.75 / +0.73 | +0.03 / +0.05 / +0.04 | 0 / 0 |
| nom x1.5 | BRTF6 | 5.044 / 5.044 | -35.42 / -30.00 / -31.21 | -35.42 / -30.00 / -31.21 | 4 / 4 |
| fast x1 | plain cone 04 | 8.954 / 8.954 | +0.35 / +0.42 / +0.37 | +0.35 / +0.42 / +0.37 | 0 / 0 |
| fast x1 | BRTF6 | 6.105 / 6.105 | +0.55 / +0.61 / +0.56 | +0.55 / +0.61 / +0.56 | 0 / 0 |
| fast x1 | h10 cone 6 | 9.658 / 9.658 | +0.74 / +0.77 / +0.75 | +0.74 / +0.77 / +0.75 | 0 / 0 |
| fast x1 | h10 cone 10 | 15.091 / 14.814 | +0.86 / +0.89 / +0.87 | +0.09 / +0.13 / +0.10 | 0 / 0 |
| fast x1.5 | plain cone 10 | 14.804 / 14.804 | +0.34 / +0.36 / +0.35 | +0.34 / +0.36 / +0.35 | 0 / 0 |
| fast x1.5 | BRTF6 | 5.078 / 5.078 | -32.00 / -26.19 / -27.54 | -32.00 / -26.19 / -27.54 | 4 / 4 |
| fast x1.5 | C10COOL | 17.409 / 17.409 | +0.33 / +0.36 / +0.34 | +0.33 / +0.36 / +0.34 | 0 / 0 |
| fast x1.5 | h10 cone 10 | 14.922 / 14.841 | +0.35 / +0.39 / +0.36 | +0.10 / +0.13 / +0.10 | 0 / 0 |
| slow x1 | plain cone 6 | 9.664 / 9.664 | +0.16 / +0.26 / -0.37 | +0.16 / +0.26 / -0.37 | 0 / 0 |
| slow x1 | plain cone 10 | 16.096 / 16.096 | +0.23 / +0.29 / -0.63 | +0.23 / +0.29 / -0.63 | 0 / 0 |
| slow x1 | BRTF6 | 5.178 / 5.178 | -14.29 / -11.34 / -12.10 | -14.29 / -11.34 / -12.10 | 4 / 4 |
| slow x1 | BRTS6 | 8.916 / 8.916 | -0.09 / +0.09 / -0.64 | -0.09 / +0.09 / -0.64 | 0 / 0 |
| slow x1 | C10COOL | 18.576 / 18.576 | +2.13 / +2.18 / -0.11 | +2.13 / +2.18 / -0.11 | 4 / 4 |
| slow x1 | C10RPL | 31.023 / 31.023 | +0.54 / +0.55 / -0.66 | +0.54 / +0.55 / -0.66 | 4 / 4 |
| slow x1 | h10 cone 10 | 16.088 / 16.088 | +0.24 / +0.29 / -0.62 | +0.24 / +0.29 / -0.62 | 0 / 0 |
| slow x1.5 | plain cone 6 | 11.537 / 11.537 | -0.29 / +0.26 / -0.57 | -0.29 / +0.26 / -0.57 | 0 / 0 |
| slow x1.5 | plain cone 10 | 17.848 / 17.848 | +0.21 / +0.28 / -0.59 | +0.21 / +0.28 / -0.59 | 0 / 0 |
| slow x1.5 | BRTF6 | 5.016 / 5.016 | -40.81 / -35.35 / -37.02 | -40.81 / -35.35 / -37.02 | 4 / 4 |
| slow x1.5 | BRTS6 | 11.739 / 11.739 | -0.49 / +0.24 / -0.79 | -0.49 / +0.24 / -0.79 | 0 / 0 |
| slow x1.5 | C6PLST | 13.203 / 13.203 | -0.38 / +0.26 / -0.50 | -0.38 / +0.26 / -0.50 | 0 / 0 |
| slow x1.5 | C10COOL | 19.712 / 19.712 | +2.14 / +2.29 / -0.12 | +2.14 / +2.29 / -0.12 | 4 / 4 |
| slow x1.5 | C10RPL | 31.556 / 31.556 | +0.11 / +0.16 / -1.08 | +0.11 / +0.16 / -1.08 | 4 / 4 |
| slow x1.5 | h10 cone 6 | 11.511 / 11.511 | -0.33 / +0.25 / -0.63 | -0.33 / +0.25 / -0.63 | 0 / 0 |
| slow x1.5 | h10 cone 10 | 17.851 / 17.851 | +0.22 / +0.28 / -0.58 | +0.22 / +0.28 / -0.58 | 0 / 0 |
