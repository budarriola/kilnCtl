# G3PLANRISE: guard 3 allows a zone without a stored model the plan's own rise

Built 2026-12-26 from the recommendation of `docs/sim/G3NOMODEL_STUDY.md` (candidate 176: bits 16, 32, 128 only). Host simulation only (`sim_realexec` on the owner plant `ownerkiln2` with the log gains Ln, i.e. gains and no model); no kiln access of any kind.
Data and scripts: `docs/sim/data/g3planrise/` (one CSV per run set, `scripts/`, `g3planrise_harness.patch.txt` = the scratch edits to `sim_realexec.c` and the prestart stubs: the G3NOMODEL harness patch plus `FAULTREAD` (the reading at the trip) and `RX_G8=<delta C>` (guard 8 on)). The false-trip and generator scripts are the study's (`docs/sim/data/g3nomodel/scripts/`).

## Rule as built

`thermal_guard.c`, the heat-off branch: for a zone with `full_power_rate_c_per_min == 0` (no model), `!no_setpoint`, a finite setpoint and `g3_neighbours` (input set by `guard3_fill_input`: another guarded zone is active, not on/off or monitor-only, not faulted, and the run is not an autotune run (`at_run`); a zone at zero duty still counts, it may be driven earlier in the window; false for every other caller), each heat-off tick adds to `g3_allow_c` the amount by which the setpoint exceeds the highest setpoint seen since the window began (`g3_sp_max_c`), the tick's addition capped at 300 C/h x dt; `g3_sp_max_c` is raised only by a new maximum (review round, section 7: the first build added every upward tick and took no downward tick back, so an oscillating setpoint ratcheted the allowance); a falling or frozen setpoint adds nothing; a new window starts at zero. The margin trips at `rise - allowance > 20 C`; the rate path at `span rate > 1.0 C/min + allowance / elapsed minutes`. Everything else is untouched (a zone with a model: bit-identical). State: 8 B per zone (`g3_allow_c`, `g3_sp_max_c`) and one input bool; on the target build `.dram0.data` headroom is 134 B and `.dram0.bss` headroom 2100 B, both unchanged (measured on the first build, not re-measured after the review round: the state size did not change); `profile_exec_status_t` is untouched.

## 1. Setpoint steps

Unit tests (`test_thermal_guard.c`, `test_g3planrise`): a planned ramp gives the allowance; a +200 C step adds at most one tick of 300 C/h (0.83 C at dt 10 s) and the margin trips as without it; a frozen and a falling setpoint give none; a restart of the window starts at zero; since the review round also an up-down-up setpoint and a frozen plan with a noisy back-off give no allowance (`test_g3planrise_new_maxima`). Profile step, resume, power recovery, segment skip and ramp assist reach the guard only as a change of the zone's commanded setpoint, so all fall under the same per-tick cap: no sequence adds more than 300 C/h of allowance. Harness rows with a step: the unlimited ramp (a jump of the setpoint to 400 C, profile 904) rows of the false-trip matrix: 0 of 160 false trips and identical to today.

## 2. One-zone kilns

The allowance is off when no other zone is driven (`g3_neighbours` false): with its own heater off nothing else heats a one-zone kiln. Numbers: today's rule gives 0 false guard 3 trips in the 190 one-zone rows of the study matrix (own1 Ln and B, `pre_oneze`, cold and 200 C starts, five seeds) and those 190 rows are byte-identical in the new build (`false_base.csv` against `false_cand.csv`). With the allowance forced on for a one-zone plant (scratch build, `oz_force.csv`) the no-sensor weld verdict is later in 24 of 36 weld rows, by 53 to 210 s, for no gain. The allowance is therefore left out for one-zone kilns and their detection stays as it is (`oz_base.csv` against `oz_cand.csv`: identical in all 36 rows).

## 3. No-sensor weld detection, zone without a model

Rows: ownerkiln2, Ln gains, no current sensor, welded relay in zone 0, 1, 2 at the start (second 5), at 300 C, at 600 C (ramps to 700 and 800 C) and in the hold (ramps to 400 C, hold 1200 s), ramps 60 / 150 / 300 C/h, seed 0 shown (seed 1 within 10 s). "trueS" = the true sensor-node temperature minus the plan at the trip, "rd" = the reading minus the plan, delay = trip minus injection. "FALSE-TRIP" = today's rule ends the firing at 1201 s, before any injection (the problem the rule cures). "no trip" gives the run end and the peak true temperature against the plan peak.

| ramp | weld at | zone | present | G3PLANRISE |
|---|---|---|---|---|
| r150/400 | start | 0 |  476s rate   trueS +55.8 rd  -4.2 |  596s rate   trueS +56.7 rd  -1.9 |
| r150/400 | start | 1 |  476s rate   trueS +58.6 rd  -4.0 |  596s rate   trueS +59.4 rd  -1.3 |
| r150/400 | start | 2 |  476s rate   trueS +68.4 rd  -2.7 |  476s rate   trueS +68.4 rd  -2.7 |
| r150/400 | c300 | 0 | 3363s rate   trueS +30.2 rd +23.0 | 3363s rate   trueS +30.2 rd +23.0 |
| r150/400 | c300 | 1 |  547s margin trueS +25.3 rd  +1.0 | 1063s margin trueS +29.9 rd +11.7 |
| r150/400 | c300 | 2 | 1636s margin trueS +28.6 rd +11.9 | 3150s margin trueS +38.8 rd +28.7 |
| r150/400 | hold | 0 | 1019s rate   trueS +31.7 rd +24.3 | 1019s rate   trueS +31.7 rd +24.3 |
| r150/400 | hold | 1 |  469s margin trueS +30.9 rd +17.1 |  469s margin trueS +30.9 rd +17.1 |
| r150/400 | hold | 2 |  839s rate   trueS +40.0 rd +28.7 |  839s rate   trueS +40.0 rd +28.7 |
| r150/800 | start | 0 |  476s rate   trueS +55.8 rd  -4.2 |  596s rate   trueS +56.7 rd  -1.9 |
| r150/800 | start | 1 |  476s rate   trueS +58.6 rd  -4.0 |  596s rate   trueS +59.4 rd  -1.3 |
| r150/800 | start | 2 |  476s rate   trueS +68.4 rd  -2.7 |  476s rate   trueS +68.4 rd  -2.7 |
| r150/800 | c300 | 0 | no trip, fin 1 peakS 811.0 (plan peak 800, ++11) | no trip, fin 1 peakS 811.0 (plan peak 800, ++11) |
| r150/800 | c300 | 1 |  547s margin trueS +25.3 rd  +1.0 | 1063s margin trueS +29.9 rd +11.7 |
| r150/800 | c300 | 2 | 1636s margin trueS +28.6 rd +11.9 | no trip, fin 1 peakS 803.0 (plan peak 800, ++3) |
| r150/800 | c600 | 0 | no trip, fin 1 peakS 811.0 (plan peak 800, ++11) | no trip, fin 1 peakS 811.0 (plan peak 800, ++11) |
| r150/800 | c600 | 1 | no trip, fin 1 peakS 826.0 (plan peak 800, ++26) | no trip, fin 1 peakS 826.0 (plan peak 800, ++26) |
| r150/800 | c600 | 2 | no trip, fin 1 peakS 803.0 (plan peak 800, ++3) | no trip, fin 1 peakS 803.0 (plan peak 800, ++3) |
| r300/400 | start | 0 | 6455s rate   trueS  +8.5 rd  -0.1 | 6455s rate   trueS  +8.5 rd  -0.1 |
| r300/400 | start | 1 |  509s margin trueS +59.6 rd -18.5 | 6125s margin trueS +28.7 rd +26.3 |
| r300/400 | start | 2 |  777s margin trueS +69.3 rd  -6.4 | 7369s margin trueS +44.6 rd +38.9 |
| r300/400 | c300 | 0 | 2381s rate   trueS  +5.8 rd  -3.3 | 2381s rate   trueS  +5.8 rd  -3.3 |
| r300/400 | c300 | 1 |  830s margin trueS  +3.8 rd -19.2 | 2333s margin trueS +16.8 rd +13.2 |
| r300/400 | c300 | 2 |  742s margin trueS  +9.8 rd -19.4 | 2572s rate   trueS +21.6 rd +11.5 |
| r300/400 | hold | 0 |  666s rate   trueS  +5.8 rd  -3.3 |  666s rate   trueS  +5.8 rd  -3.3 |
| r300/400 | hold | 1 |  499s margin trueS  +9.1 rd  -0.8 |  606s rate   trueS +11.0 rd  +3.1 |
| r300/400 | hold | 2 |  666s rate   trueS +16.5 rd  +4.6 |  666s rate   trueS +16.5 rd  +4.6 |
| r300/800 | start | 0 | no trip, fin 1 peakS 793.0 (plan peak 800, +-7) | no trip, fin 1 peakS 793.0 (plan peak 800, +-7) |
| r300/800 | start | 1 |  509s margin trueS +59.6 rd -18.5 | no trip, fin 1 peakS 796.0 (plan peak 800, +-4) |
| r300/800 | start | 2 |  777s margin trueS +69.3 rd  -6.4 | no trip, fin 1 peakS 796.0 (plan peak 800, +-4) |
| r300/800 | c300 | 0 | no trip, fin 1 peakS 794.0 (plan peak 800, +-6) | no trip, fin 1 peakS 794.0 (plan peak 800, +-6) |
| r300/800 | c300 | 1 |  830s margin trueS  +3.8 rd -19.2 | no trip, fin 1 peakS 797.0 (plan peak 800, +-3) |
| r300/800 | c300 | 2 | no trip, fin 1 peakS 797.0 (plan peak 800, +-3) | no trip, fin 1 peakS 797.0 (plan peak 800, +-3) |
| r300/800 | c600 | 0 | no trip, fin 1 peakS 795.0 (plan peak 800, +-5) | no trip, fin 1 peakS 795.0 (plan peak 800, +-5) |
| r300/800 | c600 | 1 | no trip, fin 1 peakS 796.0 (plan peak 800, +-4) | no trip, fin 1 peakS 796.0 (plan peak 800, +-4) |
| r300/800 | c600 | 2 | no trip, fin 1 peakS 797.0 (plan peak 800, +-3) | no trip, fin 1 peakS 797.0 (plan peak 800, +-3) |
| r60/400 | start | 0 |  476s rate   trueS +65.3 rd  +7.8 |  476s rate   trueS +65.3 rd  +7.8 |
| r60/400 | start | 1 |  476s rate   trueS +59.8 rd  +7.2 |  476s rate   trueS +59.8 rd  +7.2 |
| r60/400 | start | 2 |  476s rate   trueS +76.8 rd  +9.2 |  476s rate   trueS +76.8 rd  +9.2 |
| r60/400 | c300 | 0 | FALSE-TRIP before injection (1201 s) | 1113s rate   trueS +33.5 rd +21.2 |
| r60/400 | c300 | 1 | FALSE-TRIP before injection (1201 s) |  511s margin trueS +33.2 rd +15.1 |
| r60/400 | c300 | 2 | FALSE-TRIP before injection (1201 s) |  759s rate   trueS +41.0 rd +22.7 |
| r60/400 | hold | 0 | FALSE-TRIP before injection (1201 s) |  536s rate   trueS +24.2 rd +15.5 |
| r60/400 | hold | 1 | FALSE-TRIP before injection (1201 s) |  423s margin trueS +28.6 rd +19.0 |
| r60/400 | hold | 2 | FALSE-TRIP before injection (1201 s) |  536s rate   trueS +34.3 rd +22.1 |
| r60/700 | start | 0 |  476s rate   trueS +65.3 rd  +7.8 |  476s rate   trueS +65.3 rd  +7.8 |
| r60/700 | start | 1 |  476s rate   trueS +59.8 rd  +7.2 |  476s rate   trueS +59.8 rd  +7.2 |
| r60/700 | start | 2 |  476s rate   trueS +76.8 rd  +9.2 |  476s rate   trueS +76.8 rd  +9.2 |
| r60/700 | c300 | 0 | FALSE-TRIP before injection (1201 s) | 1113s rate   trueS +33.5 rd +21.2 |
| r60/700 | c300 | 1 | FALSE-TRIP before injection (1201 s) |  511s margin trueS +33.2 rd +15.1 |
| r60/700 | c300 | 2 | FALSE-TRIP before injection (1201 s) |  759s rate   trueS +41.0 rd +22.7 |
| r60/700 | c600 | 0 | FALSE-TRIP before injection (1201 s) | no trip, fin 1 peakS 715.0 (plan peak 700, ++15) |
| r60/700 | c600 | 1 | FALSE-TRIP before injection (1201 s) | 1232s margin trueS +22.1 rd +19.8 |
| r60/700 | c600 | 2 | FALSE-TRIP before injection (1201 s) | no trip, fin 1 peakS 723.0 (plan peak 700, ++23) |


Table above = the first build (the commit before the review round), seed 0. Re-measured with the final rule: section 7. The statements below replace the first build's text, which understated the cost.
- Over-temperature at the trip: in the first build's 300 C/h start rows the true temperature at the trip is lower than today's (today trips early while the plan is still low); the reading at the trip is above the plan by up to +38.9 C (one row, today -6.4 C): the 20 C margin plus the tube lag. Other rows: section 7.
- A cap on the total allowance was measured (60 C per window, `weld_cap.csv`, `false_cap.csv`): it brings back 30 false trips in 1000 (25 on Ln, 5 on B) and makes the 60 C/h rows false-trip before the injection, so it is NOT proposed.
- Without a current sensor, a weld in a zone that tracks its plan may not be detected for the rest of the firing. It is detected later or not at all wherever the plan rises about as fast as the weld: 150 C/h to 800 C and to 1000 C, weld at 300 C, zone 2: 1636 s on today's rule, no trip at all with the allowance (both seeds; the peak stayed 3 to 12 C under the plan peak). The earlier text 'up to 25 minutes' came from a plan that stops at 400 C and was wrong as a general statement. Guard 4 and the Pico's S2 (75 C over the highest setpoint for 120 s) are what remain; the over-temperature actually reached is in section 7.
- With a current sensor the rows are identical to the first build and differ from today only where today false-trips (section 7). With guard 8 on (150 C delta) the first build's weld rows were identical to guard 8 off (`g8weld_*.csv`, 54 of 54 equal in both builds); not re-run after the review round.

## 4. Autotune paths

Bring-up and the single-zone STEP method build their own guard input and never set `g3_neighbours` (read; the single-zone STEP method also sets `no_setpoint`), so they are unchanged by construction. The all-zones autotune heat-up is NOT such a path: it is an executor run (`at_run`) and goes through `guard3_fill_input`, and `zone_load_model` forces the model off in an autotune run, so every zone would have qualified for the allowance (review finding M1; the reviewer measured weld at 300 C and at the start, 300 C/h, gains with a model: 830 s and 509 s became no trip, with `at_run` forced in `sim_realexec`; not an actual autotune). The fix is `g3_neighbours = ... && !s_exec.at_run`, pinned by `test_g3planrise_neighbours_wiring` (a mutation removing the gate is caught). I did not run an autotune simulation on the final build; the claim rests on the gate, the unit test and reading the code. The earlier text citing `sim_at_e3q` byte-identical output does not apply to the executor heat-up: `sim_autotune_e3q.c` builds its own guard input and never sets `g3_neighbours`, so that result says nothing about this path (it still holds for the paths that use their own input). `sim_ownerkiln2` and `sim_tube_study` output on the first build matched `origin/dev` (78 of 78 and 385 of 385 checks); not re-run after the review round.

## 5. Guard 8 (cross-zone) on

`RX_G8=150`: 152 false-trip rows (own3 Ln nom and as-run, own3 B nom, own1 Ln, tube and weak presets, two seeds): today 12 false guard 3 trips, new build 0; the trips by other guards are the same count in both builds (the 200 C start artefact of the study). Weld rows: see section 3.

## 6. Text

The trip text is unchanged (`heat commanded off N s but temperature rose X C`); X is the reading's rise, not reduced by the allowance. `docs/SAFETY_CASE.md` (guard 3 section) states the rule.

## False trips and identity

False-trip matrix of the study (1000 rows, 11 plants, cold and 200 C starts, five seeds), WITH current sensors (the study's `g3nm_lib.py` never sets `RX_NOCT`, so the first build's 0 of 1000 was measured with sensors only): today 77 guard 3 false trips, now 0; the 77 differing rows are exactly today's guard 3 trips. Without sensors: section 7.

## Mutations (`tools/negtest.ps1`)
First build, 8 of 8 caught: allowance removed, cap removed, allowance for a zone with a model, `no_setpoint` gate removed, allowance on a frozen setpoint, rate path without the allowance, window restart not clearing the allowance, neighbour gate removed. Command: `build_host_tests.ps1 -Only "test_thermal_guard\.c"`, pattern `FAIL ... test_thermal_guard.c`.
Review round, 5 of 5 caught (`build_host_tests.ps1 -Only test_main` for the first, `-Only profile_executor_prestart` for the other four): the old ratchet rule (every upward tick adds, `if (true)` at the maximum update); `at_run` gate removed; a faulted neighbour counted; a one-zone kiln counted; an exempt (on/off or monitor-only) neighbour counted. A first negtest attempt with `-Only test_main` for all five missed four because the executor-wiring tests live in `profile_executor_prestart`, not in `main`; the second run used the right executable.

## 7. Review round (Opus safety review of the first build, 2026-12-26)

Changes: (H1) only a new setpoint maximum in the window adds to the allowance, `g3_sp_prev_c` became `g3_sp_max_c`; (M1) the neighbour input is off in an autotune run; (LOW) a faulted neighbour does not count; (M4) tests through `guard3_fill_input`; text corrected. Measured on three scratch builds of `sim_realexec` (the study harness patch plus this package's patch applied to `origin/dev` as base, to the first build and to the final build), host simulation, no kiln access. Data and scripts: `docs/sim/data/g3planrise/fix/` (`scen.py` scenarios, `false_nc.py` matrix with `NOCT=1` for no sensors, `weld.py`; `summ.py`, `falsesum.py` tables). Columns: base = `origin/dev` before the package, first = the first build, now = final.

**False guard 3 trips, 1000-row matrix (rows identical between first and now in both modes):**

| Mode | base | first | now |
|---|---|---|---|
| with current sensors | 77 | 0 | 0 |
| no current sensor (`RX_NOCT=1`) | 268 | 110 | 110 |

Without sensors the remaining 110 are the same as the first build: pre_small 35 (ramps 60, 150, 300 C/h and unlimited), pre_tube 30, pre_notube 34, pre_large 5 and pre_weak 5 (60 C/h), own3 Ln as-run 1. The tube preset at 300 C/h and the small preset at 150 and 300 C/h still false-trip guard 3 in every one of their rows, as on base. This is NOT cured by this package. One-zone rows are identical to base in both modes. Rows differing from base: with sensors 77 (exactly base's guard 3 trips); without sensors 179: 158 base guard 3 trips are gone (118 of them now finish, 40 now end with guard 1, the 200 C start artefact of the study) and 21 still trip guard 3 but at another time.

**Reviewer H1 scenario** (preset `size_6h_3z`, no model, no sensor, 300 C/h to 800 C, 2 h hold, weld at 700 C, 3 zones x 4 seeds):

| Build | Result |
|---|---|
| base | guard 3 in 12 of 12, 174 to 1152 s after the weld, true excess -15 to +5 C |
| first | guard 3 in 0 of 12 (guard 4 in 11, no trip in 1), true excess +38 to +66 C (peak 863 C where no trip) |
| now | guard 3 in 12 of 12, 577 to 3086 s after the weld, true excess -10 to +16 C |

**Weld at 150 C/h, plan to 1000 C, no sensor** (owner plant, Ln gains, weld at start, 300, 600, 900 C, 3 zones x 2 seeds = 24 rows): guard 3 trips base 10, first 8, now 8 (the two rows lost are zone 2 at 300 C, 1636 s on base, no trip now, peak 988 to 992 C against 1000); true excess at the trip +30 to +69 C in the rows that trip (largest at the start of the ramp, same on base); first and now identical.

**Planned cooling** (profile 300 C/h to 600 C, hold 600 s, cool at 100 C/h to 200 C; weld at 300 C, in the hold, in the cooling; owner plant 18 rows and the large preset 12 rows, no sensor): guard 3 trips base 30, first 21, now 30; true excess at the trip: base -27 to +19 C, first up to +76 C (guard 4 in 9 rows), now 0 to +25 C. The reviewer's row (zone 1, weld at 300 C: base 830 s at +4 C, first 20427 s at +211 C) is 5828 s at +4 C now. Rows that trip later than base remain (owner plant zone 1, weld at 300 C: 830 s on base, 5828 s now, both at +4 C). In the large preset hold rows base trips only at about 25000 s (-27 to -5 C, after the plan had cooled) and now at 412 to 962 s (+6 to +25 C).

**Cooling variant, not adopted:** dropping the allowance for the rest of the window once the setpoint is more than 5 C below `g3_sp_max_c` (patch `fix/cooling_variant.patch.txt`) gives identical numbers: false trips 0 with and 110 without sensors (same rows, 1000 of 1000 rows equal to the simple rule), cooling rows 30 of 30 identical, 150 C/h rows identical; only the reviewer's H1 scenario changes (the maximum true excess +16 C becomes +7 C). Because the criterion for adopting it was a planned-cooling weld still caught much later than base, and the final rule already gives guard 3 in 30 of 30 cooling rows within +25 C, the simpler rule is kept.

**Weld rows without a sensor** (`weld.py`, 108 rows: 3 ramps to 400 C and 3 to 700 or 800 C, 3 zones, 2 seeds, 3 weld points): the first build and now differ in 10 rows, all 300 C/h to 400 C (the weld trips 107 to 3157 s earlier now, 2 to 26 C less true excess, e.g. zone 2 at the start: 7374 s at +44.6 C first, 4217 s at +18.0 C now; base 782 s at +69.3 C). Against base, eight rows that base catches are not caught now (zone 2 at 300 C and 150 C/h to 800 C, two seeds, 1636 s on base; zones 1 and 2 at the start and zone 1 at 300 C of 300 C/h to 800 C, six rows, 509 to 830 s on base): the welded zone follows its plan and the firing ends with the peak between 4 C under and 3 C over the plan peak. 22 more rows trip more than 60 s later than base, by up to 4201 s. With current sensors (108 rows): identical to the first build, 24 rows differ from base (base's false trips before the injection).

**Second safety review (564 real-executor firings, base against the build with the rule above, host simulation):** guard 3 trips in 39 of 39 rows of the H1 scenario; the true excess is at most +19.1 C in 38 of them and +35.1 C in one (weld in zone 0, 3732 s after the weld; a heat-off window that starts while the lead back-off is deep counts the back-off's recovery once, about 15 C there). The weak preset, whose six rows in `h1_*.csv` are empty, trips in 9 of 9 rows at no more than +9 C. The final peak of a missed weld hides what happens on the way. Owner plant, log gains, no sensor:

| Plan and fault | Base | Now |
|---|---|---|
| 120 C/h to 900 C, weld zone 2 at 300 C | guard 3 at 1108 s, +31.5 C | no trip, up to +30.8 C more than 1 h after the weld |
| 120 C/h, weld zone 0 at 200 C | guard 3 at 863 s, +26 C | no trip, +27 C after 1 h |
| 100 C/h, weld zone 0 at 300 C | guard 3 at 1040 s, +21 C | no trip, +22.5 C after 1 h |
| 100 C/h, weld zone 2 at 300 C, zone 0 at 40 % power | guard 3 at 1063 s, +32 C | guard 1 after 43052 s, +35 C after 1 h |
| 100 C/h, weld zone 0 at 300 C, neighbour at 40 or 60 % power | guard 3 at 1809 or 1435 s, about +23 C | no trip, +23 C after 1 h |

Guard 4 did not trip in these rows although three of them passed its 25 C band. The largest excess in `weld_now_ct0.csv` is +77.0 C, the same as on base. After the review one more change was made: a tick without a finite setpoint, or the loss of the last neighbour, freezes the allowance instead of clearing it (a healthy zone 90 C into its plan tripped on that tick); this has unit tests only.

Consequence for the safety case: without a current sensor, a weld in a zone that tracks its plan may not be detected for the rest of the firing, and the zone may run about 20 to 35 C above the moving plan for more than an hour. Guard 4 (excess over the plan) does not always catch it; guard 4 and the Pico's S2 are what remain until the end of the firing, where the ESP withdraws its heat request and the Pico opens K4. With a current sensor the weld verdict is unchanged. The false trips without sensors that remain are the same as on base for the rows listed above.

Measured here: everything in this section. Only read, not measured: the target build (RAM headroom, flash), guard 8 on, the single-zone autotune, the all-zones autotune heat-up after the `at_run` gate (unit test only), Pico behaviour.
