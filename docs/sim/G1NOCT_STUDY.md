# G1NOCT study: the guard 1 trip that atrelayl2 added to a kiln without current sensors

Measurement and recommendation only. No firmware changed in the committed tree. Base: origin/dev cadbcf949 (atrelayl2 landed). "Before" is its ancestor 88655da18 (the commit before 8fdbf1d1d, the dead-time change); "after" is dev tip. Data and scripts: `docs/sim/data/g1noct/`. Scratch builds and raw per-row logs are in `C:\wt\g1noct_out` (not committed). The scratch firmware patch used for the options is `docs/sim/data/g1noct/g1noct_scratch.patch.txt` (never for landing). All numbers are host simulation (`sim_tube_study ownerreal --firing`, one process per row, driver `docs/sim/data/athigh/atrelayl_run.py`), not a kiln.

## 1. Reproduction (measured)

Row: x2 plant (variant nominal, 44000 J/C), Top ratio stock, stated T_test 910 C, firing cone 10 with a 10 min hold, no environment switch.

| build | environment | guard trips in the cone 10 hold-10 firing |
|---|---|---|
| before (88655da18) | none | 0 |
| after (dev tip) | none | 1: ESP zone 2, G1, t=60744 s |
| after | `KILN_ATHIGH_RELIEF=1` only | 1 (same) |
| after | `KILN_TUBE_CT=1` only | 1 (same) |
| after | `KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1` | 0 |

So "no trip with a current sensor" needs both switches: `KILN_TUBE_CT=1` alone feeds only the CT reading; the relief inputs (absolute 1.5 A floor and every channel's own setpoint for the over-setpoint peer gate) come from `KILN_ATHIGH_RELIEF=1`. What stops the trip is `g1ct_relief` (`thermal_guard.c:455`), which needs the zone's own CT evidence. The earlier statement "with `KILN_TUBE_CT=1` there is no trip" (ATLOW_STUDY 13.9) is true only with the relief switch set as well.

## 2. Why it trips (measured, with the one inferred step marked)

Commands: `KILN_TUBE_DUMP=50000,62000` on both builds, then `g1noct_trace.py` (`g1noct_trace_after.txt`, `g1noct_trace_before.txt`).

The trip line: `t=60744 s (16.87 h) ESP zone 2: heating but rose only 1.60C in 15.0min (need >=7.50C) | rd 1269.6 sp 1276.2 duty 0.83; window 900 s avg duty 0.89 min duty 0.78 rise 1.60; slow_climb_ok 1 g1_defer 0 finish_short 0`.

- Zone 2 reads 1269.6 C against a setpoint of 1276.2 C: 6.6 C below, which is outside the 3 C band, so guard 1 takes the climbing branch (`thermal_guard.c:739`). The setpoint reached its peak 1276.2 C at about 60236 s (trace); the guard 1 window (59844 to 60744 s) therefore spans the last 6 C of setpoint ramp and about 500 s of a flat setpoint. This is the arrival wait before the hold timer, not a hold with a climb requirement: the printed hold end 17.03 h minus the 600 s hold puts the hold timer start at about 60708 s (inferred from the end time), 36 s before the trip.
- Rise 1.60 C in 15 min is 0.107 C/min. Guard 1 needs `expected = 0.5 C/min x 15 min = 7.5 C` (`thermal_guard.c:807`; the slow-climb 0.15 C/min relaxation at line 802 needs duty >= 0.95, and the duty here is 0.83).
- Why no relief: g1_relief (`thermal_guard.c:835`) needs window minimum duty >= 0.6 (met, 0.78) AND climb >= 0.2 C/min (not met, 0.107). `g1ct_relief` needs CT evidence (none here). `finish_short` is 0 and `g1_defer` is 0. The deferral during an arrival wait (`arrival_g1_defer_tick`, `profile_executor_ramp_assist.c:550`) covers only the first `EXEC_ARRIVAL_SETTLE_WINDOW_S` = 300 s of the wait (the 10 stall buckets of 30 s fill, `profile_executor_internal.h:1720`), so it had run out by about 60540 s. The finish-short latch is evaluated by the executor only at the closed-to-open tick of the arrival gate (`profile_executor_ramp_assist.c:904` to `917`); a scratch print on that tick showed no gate opening on the 1276 C segment of this firing (only the earlier segments), so the latch never had its chance. I did not trace why the hold timer starts without that tick (the witness segment's timer rule is the likely route, `arrival_gate_median_arrived`); that step is not measured.
- Why only zone 2: the guard 1 trip also needs `g12_window_at_rail` (window average duty / rail >= 0.85, `thermal_guard.h:61`, `thermal_guard.c:400`). Zone 1 sat flat at 1268 C with a window average of about 0.77 and is never judged; zone 2 averaged 0.89. The trip depends on a 4 percent margin in average duty.
- Is the kiln healthy? Yes in the sim. Both builds reach the hold; scored-node cone errors of this row at hold 10 (bot/mid/top): after -0.76 / +0.26 / +0.21, before -0.74 / +0.13 / +0.16. Zones 1 and 2 are 7 to 9 C below the setpoint for the whole window in both builds. The window is at the setpoint approach, not a dead element: zone 2's reading is flat to rising, duty never above 1.0 or below 0.74.
- What the dead-time change did: it moved the whole approach, not the guard. After the change the setpoint trajectory leads the zones by about 6 min (setpoint reaches the peak at 60236 s against about 60540 s before) and the zones sit at 1268 C earlier (59880 s against about 61100 s). Before, zone 2 rose 4.2 C in 12 min (0.35 C/min, above the 0.2 relief) and relieved the same window; after, it has already plateaued and creeps at 0.1 C/min. Hold 10 ends at 17.03 h against 17.12 h before. The mechanism is the plant's slow final approach (tau of 3.7e4 s in the stored model, Kp 0.0126, Ti 10983 s: the proportional term of a 7 C error is about 0.09 duty), not a changed guard constant.

## 3. Scope (measured)

Without `KILN_TUBE_CT`, firing (`--firing`) rows, every row run on before and after. A row counts as tripping when a firing arm (cone 04, 6, 10, each with hold 0 and hold 10) shows a guard trip in its table.

| grid | rows (accepted) | arms tripping before | arms tripping after | new |
|---|---|---|---|---|
| x2/x3 (`--grid real`) | 56 (48) | 1 (slow 44000 stock 910, cone 10 hold 0, three G1 trips) | 2 | the nominal 44000 stock 910 cone 10 hold 10 row above |
| main (`--grid main`) | 126 (108) | 32 | 32 | none, trip texts identical |

The 32 main-grid arms are the eight slow Top 0.7 rows (4 arms each, tens to 114 G1 trips per arm) in both builds: a pre-existing no-current-sensor gap (the slow, weak Top kiln that guard 1 cannot tell from a failed element without a CT), not caused by atrelayl2. The 14 changed rows are all inside these grids. Result: 1 new trip in 182 rows (0.5 percent), and nothing on the main grid. Relay-checked results: the change touches only results with the tangent L flag, so every relay-checked result's stored dead time is bit-identical before and after (`atrelayl2_compare_out.txt`); the grids show no relay-checked row that differs. I have not seen the same trip on a relay-checked result, but the mechanism (slow final approach, one zone averaging >= 0.85 duty, window rise under 0.2 C/min, deferral spent) does not need a dwell-only model, so the same trip is possible on any plant that approaches its peak this slowly; the pre-existing slow x2 row (3 G1 trips at cone 10 hold 0 in both builds) is an example of the same class on a relay-quality result.

## 4. Options (measured on a scratch build; 14 changed rows, then the full grids for the best)

Scratch switches (patch file): `KILN_G1NOCT_TSCALE` (the tangent scale, 0.25 on dev), `KILN_G1NOCT_RAIL` (the at-rail fraction, 0.85), `KILN_G1NOCT_OPT=2 KILN_G1NOCT_GAP=g` (g1ct relief without the CT requirement, only while the reading is within g C of the setpoint; its other gates stay: reading >= 600 C, window not falling, a comparable peer within 35 C, no over-fired peer), `KILN_G1NOCT_DEFERCAP=s` (guard 1 is deferred for the whole arrival wait, capped at s seconds per dwell, instead of the first 300 s). The 14-row table is `g1noct_opts14_out.txt`; the fault part is `KILN_TUBE_PART=faults` (dead element, K4 open, frozen and noisy-frozen reading, welds, half-power zone) compared line by line with dev (`g1noct_faults_*.txt`).

| option | x2 row | other rows fixed or worse (14 rows) | cone change (max, any arm) | fault part vs dev |
|---|---|---|---|---|
| (a) nothing, document | trips | none | none | none |
| (c) tangent scale 0.5 (dead time between dev and before) | fixed | none | 0.15 cone on 1 row | not run |
| (c) tangent scale 0.35 | not fixed | none | 0.12 | not run |
| (c) revert to before (scale 1.0, undoes ATRELAY-L) | fixed | none | 0.40 cone on 11 arms (the change's measured gain lost) | n/a |
| (b1) at-rail fraction 0.90 | fixed | none | 0.00 | 5 harness FAILs: noisy-frozen reading at a 300 C ramp caught at 1857 s instead of 957 s (true field 535 C against 424 C), a half-power zone at the peak caught later |
| (b2) at-rail fraction 0.95 | fixed | none | 0.00 | not run, same direction as 0.90 |
| (b3) no-CT relief within 5 C of the setpoint | not fixed (gap here is 6.6 C) | none | 0.00 | not run |
| (b3) within 7 or 8 C | fixed | none | 0.00 | gap 8: identical to dev, line by line (0 diff) |
| (b3) within 10 C | fixed | none | 0.00 | 0 failed; one row changes: half-power zone at the peak (size_3h_3z) is no longer cut by guard 1 at 1010 s but finishes short |
| (b3) within 20 C | fixed | none | 0.00 | 4 harness FAILs: noisy-frozen reading 50 C low in the 1200 C hold caught at 1940 s against 1040 s (true field 1264 C against 1213 C) |
| (d) defer guard 1 for the whole arrival wait, cap 600, 900 or 1800 s | fixed (all three) | none | 0.00 | 900 and 1800: identical to dev, 0 diff |

Full grids without CT, cap 900 (`g1noct_defer900_*`) and gap 8 (`g1noct_gap8_*`): the new x2 row is fixed; no other row changes, in trips or in any cone value (max change 0.00); the slow x2 stock 910 hold-0 trips and the 32 slow Top 0.7 arms are unchanged by both. So no row is made worse, and no new over-fire or under-fire appears in the 182-row grids (cone numbers identical to dev).

What the table does not show. Fault part: it contains no dead element or frozen reading during an arrival wait at a peak, so (d)'s 0 diff means only that nothing in that part exercises the longer deferral. The deferral lengthens guard 1's blind time at a peak by up to the cap (the existing 300 s becomes 900 s), which is the cost to argue, not a measured one. Stuck-reading in the peak hold at setpoint minus 10 C (G1SLOW_STUDY section 9 rows, run through `sim_realexec`) was not run; option (b3) with 10 C would exempt it by construction, and 8 C leaves it inside guard 1's reach but exempts a stuck reading 6 to 8 C low (about 0.1 to 0.3 cone of over-fire if the reading is the control input). I rate (b3) the riskier of the two.

## 5. Recommendation (argued; the coordinator decides)

1. The trip is real in the sim but narrow: one row in 182, no CT, cone 10, one zone, a 0.04 duty margin, ending the hold about 10 min early. The owner's kiln has a current sensor on every zone, where this row does not trip. Option (a) is defensible.
2. If a change is wanted: (d), extend the arrival-wait guard 1 deferral from 300 s to 900 s (one guard window), keep everything else. It fixes the measured row, changes no cone value in 182 rows, and leaves the fault part unchanged. Its cost is a longer guard 1 blind time while the arrival gate waits (one window); the dead-element rows in the fault part are not inside an arrival wait, so they say nothing either way. Run the arrival-wait dead-element row (heating segment, element dead at the start of the gate wait) before landing.
3. Do not raise the at-rail fraction (b1, b2: delays real thermocouple faults) and do not take the dead time back (c: loses the ATRELAY-L gain, measured 0.40 cone on 11 arms).

## 6. Not measured

The real kiln; the stuck-at-setpoint-10 hold row; an arrival-wait dead element row; why the hold timer starts without an arrival-gate opening on this segment; the same row with real per-zone CT but no relief switch; tests (`test_thermal_guard`, executor tests) against any option (scratch patch only, no unit tests or negtest); other plants than the 182 rows.

## 7. Reproduce

Build `sim_tube_study` as in ATHIGH section 6 (`firmware\KilnFW\App\test\build_host_tests.ps1 -OutDir <dir> -Only sim_tube_study` with `KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0` set). Single row: `ATLOW_JOBS="0:44000:stock:910" python docs/sim/data/athigh/atrelayl_run.py <exe> <out> <csv> --grid list --firing` (`ATLOW_ENV="K=V,K=V"` adds switches; `KILN_TUBE_DUMP=t0,t1` as a plain environment variable gives the traces). Grids: `--grid real`, `--grid main`. Tables: `g1noct_scope.py before.csv after.csv`, `g1noct_opts.py base.csv name=csv ...`, `g1noct_trace.py raw.txt t0 t1 step`. Scratch options: apply `g1noct_scratch.patch.txt` in a throw-away worktree (`git apply`).
