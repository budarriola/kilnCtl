# COUPLING-G4: does a stored coupling matrix fault a healthy kiln in guard 4? (2026-12-27, rerun on a good binary)

Measurement and proposal only; no firmware change. Host simulation (`sim_realexec`: real executor and guards on a simulated plant). No kiln access. Base: origin/dev b26376203 plus the dropout package (ecdd7b5cc, which brings the default-off `RX_COUPLING` / `RX_COUPLING_ROW` switches); the default-off `RX_TRUTH_COUPLING` switch is added by this study. Data and scripts: `docs/sim/data/couplingg4/` (README there).

**Correction of the first version.** The first version of this study ran on a `sim_realexec` binary whose ramp assist (stretch, dwell credit, arrival gate, weak-zone release) was off; its self-check printed FAILED (59). The cause was an unclosed comment in its `RX_COUPLING_K` line that swallowed `g_stub_ramp_assist_enabled = ...` (`CONE04_UNDER_STUDY.md`). Every table, trace and the guard 4 mechanism of that version are withdrawn; everything below is rerun on a build whose self-check passes (all passed, 0 failed) and whose harness now refuses to run with the assist off unless `RX_NORAMP` is set. One-zone and other scenario rows were not rerun.

## Answer

1. **A real all-zones autotune stores no coupling at all.** `autotune_az_accept.c` (`az_accept_write_zone`, lines 68-76) clears the diagonal, the row and the column of every tuned zone, because the all-zones K is already the effective gain with the coupling inside it (`model_source` = effective). On the four plants the stored coupling is 0 in every cell. The plants' own coupling is large (0.2 to 0.98 of the heated zone's rise, table 1). A coupling matrix can only come from an older per-zone step autotune, a backup import, or a hand edit. Where one exists next to an all-zones result the matrix is applied on top of an effective K that already contains the coupling, so the hold solve counts the coupling twice. (Code reading; unchanged by the rerun.)
2. **Without stored coupling nothing in this family faults with the assist on, except the guard 3 rows** (table 2): ownerkiln3 with its autotune's own result, cone 6, no current sensor, 100 and 95 percent: guard 3 "welded relay" at 0.378 and 0.412 h on a healthy kiln. Cone 04 fine (inside +/-0.35 on ownerkiln3, ownerkiln2, small, large). Outside the band: see ROADMAP ASSIST-RESIDUE.
3. **The guard 4 fault after a stored coupling reproduces, on cone 10, not cone 6.** With ownerkiln3 and the log gains (`L.txt`), cone 10, 100 percent power, column mode: ratio 0.12, 0.15 and 0.20 fault in guard 4 on the top zone (zone 2) at 17.85, 17.90 and 17.97 h (current sensors on or off); 0.05, 0.10, 0.105 and 0.11 finish (30.7 to 30.9 h, top -1.31 cone, the same as with no coupling), 0.115 faults at 17.78 h. At 95 percent power ratio 0.12 faults at 20.45 h (no coupling: finished short, 12 h end). This is the dropout review's "near 17.9 h from a ratio of about 0.12" (`TCGAP_STUDY.md` 7.4). It needs the `L.txt` gains: ownerkiln3 with its autotune's own result finishes cone 10 at every ratio in column mode (0.05 to 0.20), and in row mode finishes at 0.05 and 0.10 and ends "guard 4 drift end, finished short" (-7.8 to -8.4 cone) at 0.12 and above; ownerkiln2 and large and small never fault. Row mode on `L.txt` finishes at 0.12 and 0.20. Cone 6 with `L.txt` at 100 percent finishes at every ratio from 0 to 0.20 (the first version's 0.11 to 0.125 window was a binary artefact); at 95 percent every ratio ends finished short (-0.43 to -0.66 bottom, -0.9 to -1.15 top), with no stored coupling not run.
4. **Mechanism (cone 10, `L.txt`, ratio 0.12, `data/couplingg4/trace/`).** Zone 2 is at the duty rail (duty 1.000 for hours; the weak top zone of ownerkiln3 cannot climb at the plan's rate) and reads 28 C under the setpoint at 62000 s, in both the 0.10 and the 0.12 run (setpoint 1174 C, zone 2 1146 C). The setpoint reaches the plateau 1176.2 C near 63000 s; zone 2 then falls (1148 to 1144 C at full power). Its gap passes 30 C at 63480 s (0.10) and 63610 s (0.12) and is 33.1 and 32.2 C at 64250 s; guard 4 ("drifted > 30 C from setpoint for 600 s after settling") ends the 0.12 run at 64253 s (17.848 h, 643 s after the crossing). The 0.10 run also holds a gap above 30 C for the same time and does not trip; I did not find what differs (the guard compares with the setpoint it sees per zone, which the stored coupling changes; not traced). A 2 C change of the gap or of the guard's own reference decides the outcome: no stable threshold in the ratio, as before.

| t (s) | setpoint | zone 2 at 0.10 | gap | zone 2 at 0.12 | gap |
|---|---|---|---|---|---|
| 62000 | 1174.4 / 1173.6 | 1146.3 | 28.1 | 1145.6 | 28.0 |
| 63000 | 1176.2 | 1148.1 | 28.1 | 1148.3 | 27.9 |
| 63600 | 1176.2 | 1145.6 | 30.6 | 1146.3 | 29.9 |
| 64000 | 1176.2 | 1144.0 | 32.2 | 1144.6 | 31.6 |
| 64250 | 1176.2 | 1143.1 | 33.1 | 1144.0 (trip, guard 4) | 32.2 |

5. **Recommendation: build nothing for coupling.** (a) The production path stores no coupling, so there is no path from an autotune to this fault. (b) The one real fault found is a power-limited top zone at the duty rail ending 2 to 3 C past guard 4's 30 C line on a firing that without coupling ends finished short or finishes at -1.3 cone. A rule that finishes a duty-rail zone short instead of faulting relaxes guard 4 for a stalled or failing zone, which needs a measurement of real faults (dead element, weld, frozen reading on the same plant) first. ROADMAP row COUPLING-G4. (c) Not built: Accept already clears its tuned zones' cells; cells between untuned zones stay and are reported as `residual_coupling`.

## Table 1: what the autotune stores, and the plant's own coupling

Stored: all-zones accept, coupling cells all 0 (code above). Autotune results used (`data/couplingg4/gains/`):

| plant | autotune result (sim) | note |
|---|---|---|
| ownerkiln3 (variant 5) | DONE 15.2 h, T_test 948 C, dwell 11400 s: gains and model, zone 1 K 3698 C tau 41828 s, zones 0 and 2 K about 1065 | `tube_study_ownerkiln3_autotune.txt` |
| ownerkiln2 (variant 4) | DONE 12.6 h, "did not settle within 4 h: no dwell result", no gains on any zone | ATOK2 finding, same as real log. Firing rows use `L.txt` |
| large (`size_6h_3z`) | e3q seed 1 reaches no dwell (16 h limit), a later seed gives a result (used) | e3q scratch patch printing RXZ |
| small (`size_90min_3z`) | e3q seed 1: result | |

Plant truth (`truth/truth_coupling.txt`): c[i][j] = reading rise of zone i / reading rise of zone j with only zone j heated, steady state; the same unit as the stored ratio.

| plant | 400 C level, c[i][j] range | note |
|---|---|---|
| ownerkiln3 | 0.75 to 0.95 | zone 2 heated: 0.75 / 0.86 on zones 0 / 1 |
| ownerkiln2 | 0.90 to 0.98 | |
| large and small (same preset) | 0.23 to 0.53 | 1200 C level 0.22 to 0.51 |

## Table 2: outcomes with the autotune's own gains, no stored coupling (assist on)

Cone per zone (bottom/mid/top) or the guard. Current sensors on unless noted. Full rows `q2.csv`. "Short" = finished short.

| plant | cone | 100 % | 95 % | 90 % |
|---|---|---|---|---|
| ownerkiln3 (own result) | 04 | +0.02/+0.03/-0.13 | +0.05/+0.09/-0.07 | -0.09/+0.04/-0.17 |
| | 6 | -0.24/+0.15/-0.81 (no sensor: guard 3 at 0.378 h) | -0.32/+0.20/-0.86 (no sensor: guard 3 at 0.412 h) | short -4.6 to -4.9 |
| | 10 | -0.39/+0.21/-1.31 | short -2.8 to -3.6 | short -6.5 to -8.0 |
| ownerkiln2 (`L.txt`) | 04 | -0.07/+0.02/-0.01 | -0.08/+0.03/-0.02 | -0.09/+0.04/-0.02 |
| | 6 | -0.06/+0.11/-0.07 | -0.06/+0.13/-0.06 | +0.12/+0.32/+0.14 |
| | 10 | -0.02/+0.19/-0.07 | unfinished at 60 h (-0.9) | short -7.0 |
| large | 04 | +0.23/+0.24/+0.24 | +0.22/+0.23/+0.23 | +0.15/+0.16/+0.16 |
| | 6 | +0.53/+0.54/+0.54 | +0.51 all | +0.16 to +0.17 |
| | 10 | +0.44/+0.43/+0.43 | +0.23 | +0.67/+0.65/+0.65 |
| small | 04, 6, 10 | +0.04 to +0.09 | same | same |

No guard fault except the two guard 3 rows (current sensor off, ownerkiln3 own result, cone 6): "heat commanded off 381 s but temperature rose 20.0 C -- possible welded relay" at 107 to 120 C on a healthy kiln; cone 04 does not trip; candidate row (package G3OWNRES). Rows outside +/-0.35: the weak top zone of ownerkiln3 (cone 6, 10), the short rows at lower power, and the large plant's cone 6 and 10 over-fire; none is a coupling effect (ROADMAP ASSIST-RESIDUE).

## Table 3: stored coupling sweep (column mode: ratio x K_dc of the heated zone; row mode: of the receiving zone)

Full rows in `q3.csv` to `q6.csv`. 100 % power, current sensors on unless noted; "fin" = finished with no change of the no-coupling cone (move at most 0.02 unless a figure is given).

| plant, gains | cone | column 0.05 / 0.10 / 0.12 / 0.15 / 0.20 | row 0.05 / 0.10 / 0.12 / 0.15 / 0.20 |
|---|---|---|---|
| ownerkiln3, `L.txt` | 04 | fin all | |
| | 6 | fin all (also 0.09, 0.11, 0.115, 0.125, 0.13, 0.14, 0.16) | |
| | 10 | fin / fin (0.105, 0.11 fin) / **guard 4, 17.85 h, zone 2** / **17.90 h** / **17.97 h** (0.115: **17.78 h**) | row 0.12 and 0.20: fin |
| ownerkiln3, `L.txt`, 95 % | 6 | short for 0.09 to 0.16 (-0.4 to -1.15) | |
| | 10 | 0.12: **guard 4, 20.45 h** (no coupling: short) | |
| ownerkiln3, `L.txt`, 90 % | 10 | short | |
| ownerkiln3, own result | 04 | fin (-0.03 to -0.04 bottom; 0.15 ends +0.22 at 12.5 h) | fin, +0.21 to -0.17 bottom, 11.9 to 18.1 h |
| | 6 | fin all (0.04 to 0.13 also) | fin to 0.15; 0.20 guard 4 drift end, short (-1.9 to -2.4) |
| | 10 | fin all | fin 0.05, 0.10; **drift end, short -7.8 to -8.4** at 0.12, 0.15, 0.20 |
| ownerkiln2, `L.txt` | 04, 6, 10 | fin, no cone change | |
| large | 04, 6, 10 | fin; cone moves toward +0.1 to +0.3 as the ratio grows (cone 6 +0.43 at 0.05, +0.15 at 0.20; cone 10 +0.45 to +0.03) | |
| small | 04, 6, 10 | fin, within 0.1 | |

Faults and finished-short ends appear only on ownerkiln3 (the plant whose zone 2 is at the duty rail at the plateau). Threshold: none stable (above). The cone 10 fault window with `L.txt` is ratios 0.115 and above in column mode, none in row mode.

## Limits

- One autotune seed per plant, one power variation per row, no sensor noise seeds. Presets ran at the e3q ambient (25 C) for the autotune and the executor's ambient for the firing.
- ownerkiln2 has no autotune result on dev; its rows use `L.txt`.
- The first version's trace and the "cone 6 window" are withdrawn; the "unf" 60 h rows were not run to the end.
- Why ratio 0.10 passes where 0.12 trips with the same gap above 30 C for the same time is not traced.
- No negtest, no unit test, no target build: nothing in firmware was built. `sim_realexec.c` got the default-off `RX_TRUTH_COUPLING` switch and the ramp assist guard (refuses a binary with the assist off unless `RX_NORAMP`).
