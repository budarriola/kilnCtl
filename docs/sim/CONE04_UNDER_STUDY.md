# CONE04-UNDER: why simulated cone 04 firings ended 0.5 to 0.9 cone cool (2026-12-27)

Study and proposal; no firmware change, no kiln access. Host simulation (`sim_realexec`, real executor and guards on a simulated plant). Base origin/dev b26376203. Data and scripts: `docs/sim/data/cone04under/` (README there).

## Answer

1. **The under-fire is a harness artifact, not a controller defect.** The COUPLING-G4 binary that produced table 2 (`COUPLING_G4_STUDY.md`) ran with the ramp assist (stretch, dwell credit, arrival gate, weak-zone release) switched OFF, although the executor reads it as default ON (`ramp_assist_cfg_enabled()`, ON since 2026-11-19). Evidence: (a) that binary's own self-check prints `FAILED (59 failed)`, the same source file plus only its two default-off switches built from a clean dev tree prints `all passed (0 failed)` (`selfcheck_two_builds.txt`); (b) a one-line probe in `ramp_assist_cfg_enabled()` prints `RAENABLED -> 0` in the COUPLING-G4 layout and `-> 1` on dev; (c) the dev binary with `RX_NORAMP=1` reproduces the finding digit for digit: ownerkiln3 own autotune result cone 04 at 100 / 95 / 90 percent power -0.57/-0.51/-0.71, -0.43/-0.31/-0.56, -0.20/-0.01/-0.30 (finding: -0.57/-0.50/-0.71, -0.43/-0.31/-0.55, -0.20/-0.01/-0.30); ownerkiln2 with `L.txt` -0.68/-0.56/-0.61 and 95 percent -0.91/-0.76/-0.83. Cause (found by the coordinator): the `RX_COUPLING_K` line added to `sim_realexec.c` in that tree has a comment that is never closed (its text ends "... or a backup import can." without `*/`), so it swallowed the following lines up to the next `*/`, among them `g_stub_ramp_assist_enabled = getenv("RX_NORAMP") == NULL;`. Not a compiler or memory problem. A scan of the committed `sim_realexec.c` finds no `/*` inside a comment and no unclosed comment (MSVC `cl` has no `-Wcomment` equivalent in the build script's flags; the scan is a one-off python check, not a gate). The COUPLING-G4 study saw the failing self-check ("onezone pins also printed FAIL") and set it aside; it has been rerun on a good binary (`COUPLING_G4_STUDY.md`).
2. **With the ramp assist on (the product), cone 04 is inside +/-0.35 everywhere it was asked.** Ownerkiln3, own autotune result, medium rate hold 10: +0.02/+0.03/-0.13 at 100 percent, +0.05/+0.09/-0.07 at 95, -0.09/+0.04/-0.17 at 90. Ownerkiln2 (`L.txt`) -0.07/+0.02/-0.01 (-0.09 worst at 90 percent). 12 designed schedules (slow 44, medium 60, fast 100 C/h last ramp, hold 0, 10, 30 min, peak designed so the plan's heat work is exactly cone 04) range -0.19 to +0.30 on ownerkiln3 and -0.09 to +0.11 on ownerkiln2. The over side is the one to watch: hold 30 gives +0.25/+0.21/+0.09 (medium) and +0.30/+0.27/+0.15 (fast) on ownerkiln3.
3. **Built (test side only): the harness refuses a binary whose ramp assist is off.** One guard line after `rx_configure_zones` in `rx_fire` of `sim_realexec.c`: `RX_NORAMP` unset and `ramp_assist_cfg_enabled()` false -> `RAMP ASSIST OFF without RX_NORAMP ... refused`, no firing. Scratch check on the broken layout earlier: refusal printed; dev layout runs as before. The sim_realexec self-check passes with it (all passed, 0 failed). Nothing for the controller: no end-rule, gain or late-look change is justified by these numbers (the late look stays hold 0 only; edge offset 0; step-peak over-fire accepted, as ruled). Rows outside the band with the assist on are ROADMAP ASSIST-RESIDUE.

## What the owner should expect on witness cones (cone 04 firing, nothing changed)

With the ramp assist on (default; confirm the setting is not off): cone 04 about at tip-touch on all three levels; ownerkiln3 model bottom +0.02, middle +0.03, top -0.13 cone, so the top shelf's cone 04 a little less bent than the bottom's (a hair), cone 05 flat, cone 03 upright. Spread across zones 0.15 cone on ownerkiln3, 0.10 on ownerkiln2. The firing runs 11.1 to 11.7 h in the sim (ramp stretched 1 to 1.5 h by the assist), longer on a slower real kiln (the sim heats about 3 times faster than the real kiln, `project_real_kiln_measured_2026_12_19`). If the ramp assist were switched off in the kiln's settings the same schedule would end 0.5 to 0.7 cone cool: cone 04 only part-way bent (the finding), cone 03 upright. Not measured on the real kiln.

## 1. The harness firing vs the product

The harness cone 04 (RXPROF 14, `h10 cone 04`): candle 60 C/h to 90 C hold 1 h, 150 C/h to peak - 100 C, 60 C/h to the peak 1056.8 C, hold 10 min, peak designed (bisect on the model's heat work, as `sim_witness` / `sim_tube_study.c` `design_peak`) so the plan ends on F = 1 (planf 0.99997). The product has no schedule generator: the web Profiles page offers the built-in catalogue (`profiles_builtin_table.inc`) and the owner's own schedules. Built-in cone 04 entries run too: Bartlett Fast Bisque (BTFB04, 66/166/83/100/60 C/h, 1062 C, hold 0; plan -0.09 cone), Bartlett Slow Bisque (BTSB04, to 1052 C at 44 C/h, hold 0; plan -0.33), Plainsman C04PLTP (55 C/h, 1060 C hold 10 min, drop-and-hold; plan +0.16). Sim end (ownerkiln3 / ownerkiln2): BTFB04 +0.07/+0.08/-0.09 / +0.02/+0.11/+0.08; BTSB04 -0.02/-0.04/-0.16 / -0.07/+0.02/-0.01; C04PLTP +0.06/+0.09/-0.09 / -0.04/+0.06/+0.02. All inside. The 12 designed schedules: `profiles_ok3_ok2.csv`.

## 2. Where the missing heat work came from (the ramp-assist-off rows only)

Ownerkiln3 own result, medium hold 10, ramp assist off (trace in the data): the final 60 C/h ramp is faster than the kiln can climb at 100 percent power (zones 0 and 2 at duty 1.00 from 950 C up). The hold clock starts when the setpoint reaches 1056.8 C, the zones read 1037/1039/1032 C then, and over the hold 3.5 C in 610 s (about 20 C/h against the plan's 60). The hold ends on its timer with the readings 16 to 22 C under the setpoint, true node peaks 1041/1042/1037 C: heat work 0.36/0.40/0.27 of the plan's, -0.57/-0.51/-0.71 cone. Split:
- reading against true ware temperature (tube lag, tc offset): small. The sheath lag is 60 s x 1 C/min = 1 C at 60 C/h; the offset is 0 in the sim; the readings are within 2 C of the true node at the hold end (1040.5/1041.6/1034.9 read against 1041/1042/1037 true).
- last-hour climb against the table's rate: 20 C/h against 60 C/h.
- setpoint-to-reading lag at the end: 16 to 22 C (stretch 0.00 h, arrival wait 0 s, `DIAG max lag 26/23/26 C`).
- the rule that ends the firing: the hold timer on the setpoint. No forecast exists (weak-zone release `E nan`, mask 0). So the controller does not believe it reached cone 04; with the assist off it has no way to know and ends on the clock. With the assist on, the stretch (1.46 h) and the arrival gate (5161 s wait) hold the setpoint until the zones arrive, and the weak-zone release ends the run at 11.693 h on its forecast (reason 1 equal miss, E +0.114): true cone +0.02/+0.03/-0.13, peaks 1048/1049/1044 C.

## 3. Why more power looked worse and cone 6 better

In the assist-off rows only (95 and 90 percent power ended later, 11.7 and 14.0 h against 10.6 h, because a weaker kiln takes longer to arrive and the hold then sits at a higher true temperature). I did not isolate it further once the rows proved to be off-state rows. With the assist on there is no such trend: ownerkiln3 cone 04 +0.02, +0.05, -0.09 for 100, 95, 90 percent; ownerkiln2 -0.07, -0.08, -0.09; large +0.22, +0.22, +0.15; small +0.04. Cone 6 under the assist-off binary was closer on ownerkiln2 (+0.34/+0.51/+0.33) only by luck of the plant; with the assist on it is -0.06/+0.11/-0.07.

## 4. Gains, start temperature, seeds (assist on, cone 04 medium hold 10)

| plant, gains | bottom/mid/top, end |
|---|---|
| ownerkiln3, own autotune result | +0.02/+0.03/-0.13, 11.7 h |
| ownerkiln3, `L.txt` | +0.04/+0.12/-0.12, 11.1 h |
| ownerkiln2, `L.txt` | -0.07/+0.02/-0.01, 11.2 h |
| large, small (own results) | +0.22/+0.23/+0.23; +0.04 all |
| bench defaults (kp 0.02, Ti 900 s, no model; the product refuses a start without stored gains): ownerkiln3 / ownerkiln2 / large / small | -0.20/+0.15/-0.15 in 21.9 h; -0.16/-0.02/-0.09; -0.11/+0.19/+0.20; +0.15/-0.21/+0.06 |
| start 18 C and 28 C (ownerkiln3, ownerkiln2, large, small) | each within 0.02 cone of the 22 C row |
| 3 noise seeds (same four plants) | within 0.03 cone |

## 5. Rows outside the band that were not the question (assist on, found on the way)

Not cone 04; listed so they are not lost, none studied: ownerkiln3 cone 6 top -0.81 and cone 10 top -1.31 (the weak top zone, WT/C10WEAK class), ownerkiln3 cone 6 at 90 percent and cone 10 at 95 and 90 percent end finished short (plateau end, -2.8 to -7.3 cone); ownerkiln2 cone 10 at 95 percent unfinished at the 60 h cap, at 90 percent short; large cone 6 +0.53 and cone 10 +0.44 over (stretch 2.5 h and 0 h, no release); one-zone large (`RX_ONEZONE=1`) cone 04 +0.03 but cone 6 finishes short -0.87, cone 10 -7.58; ownerkiln3 bench-default gains cone 10 faults (guard) at 14.9 h. Full rows: `q2_rerun_dev.csv` (the COUPLING-G4 table 2 jobs on the dev binary) and `gains_seeds_start_noramp_power.csv`. COUPLING-G4's table 2 should be read with this correction: every row of it came from the assist-off binary.

## Limits

- The one-zone row is the large preset collapsed with `RX_ONEZONE=1` and zone 0's autotune result, not a one-zone ownerkiln fit.
- Cone 6 and 10 were run on the existing RXPROF rows only (hold 10), not the hold and rate variants.
- Simulation only; the real kiln heats about 3 times slower than the sim, so its assist stretch and end time will differ.
- No firmware, no negtest (no new check or test was added); the guard line is in `sim_realexec.c` (`harness_guard_line.txt` keeps the text).
