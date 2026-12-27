# AT_OWNERKILN3: the all-zones autotune again on the owner's kiln, today's dev firmware

Host simulation only (study of 2026-12-26). No kiln, board or kiln address was touched; nothing shipped changes. Base: origin/dev `b043a7a03`. Plant: `ownerkiln3` (variant 5, `OWNERKILN3_MODEL.md`), brackets nominal / low / high, three seeds each (autotune seed 0 = nominal power, 1 = x0.98, 2 = x1.02, as ATDWELL2 and ATPLAN-SOAK; firing variation 0 = nominal supply). Wizard settings only, candling No (the engine default, `autotune_engine_run_all`), sensor on, real guard mode, kiln maximum 1355 C. Every number is a sim number; the plant's cold first response is about 3x too fast, its middle zone still creeps longer than the real one (`OWNERKILN3_MODEL.md`), and the plant above 951 C is an extrapolation. Data, runners and patches: `docs/sim/data/at_ownerkiln3/` (README.txt there).

## The answer first

1. **Yes, a start today gives a result you can save, but only on request, in 13 to 16 h, and not every time.** At the default level (948 C) and at every cone from 04 to 8, 3 to 9 of 9 rows end DONE "saveable on request" (relay skipped for time, level lowered by the climb detector; never saved automatically); the other rows end "refused" at the 4 h dwell maximum or the 16 h limit because the middle zone's hold duty is still falling 4 to 15 percent per 2 h (the stop rule asks for under 3 percent). Entering set L (gains, model, loss curve, 197 L, 3 x 3600 W) first changes nothing: the 99 rows are identical in class, level taken and time.
2. **The gains are as good as set L for a cone 04 firing and worse for cone 6.** Cone 04 with the autotune gains: -0.05 to +0.09 / -0.03 to +0.08 / -0.20 to -0.08 cone (bottom / middle / top) in 11.6 to 11.8 h, 0 trips (set L +0.04 / +0.12 / -0.12 in 11.1 h, bench gains -0.03 / +0.18 / -0.19 in 10.3 h). Cone 6: 16 of 21 nominal-bracket firings with autotune gains end at 1092 C, 5.9 cones short (set L reaches 1183 C, -0.26 / +0.18 / -0.84 in 18 h); the autotune gains differ from L in the middle zone's missing loss curve, a 25 percent lower middle Kp and slightly different K / tau / dead time, and replacing any one of these three with L's restores the reach (one row each, 18.7 to 20.2 h), so the reach near 1100 C is a threshold, not one cause. Cone 10 does not finish on this plant with any gains (23 to 40 h, short).
3. **Start at cone 5 (1186 C; the engine then tests at 957 to 964 C): 9 of 9 saveable, 13.6 to 15.2 h (median 14.6 h), 92 to 105 kWh.** With the real top thermocouple's 5 or 8 C step it falls to 6 of 9 (13.4 to 15.5 h), cone 8 gives 8 of 9 and 6 of 9; cone 04 firings with those gains stay within -0.07 to +0.04 / -0.02 to +0.06 / -0.24 to -0.13. Levels at or above cone 1 are all lowered to 929 to 990 C by the climb detector, so the stated level mostly changes where in the climb the detector fires, not what is measured; the 9-row differences between them (3, 9, 3, 7, 3 of 9 for cone 1, 5, 6, 8, 10) are partly that lottery. Do not start at cone 022 or 018: they give an automatic "result" in 10 to 13 h, but the middle zone's Kp 0.003 to 0.004 faults all 18 cone 6 firings (9 per level, guard 4 at 17 to 28 h).

## 1. Outcomes per level (autotune from cold, wizard settings; `results/tables.md`, `results/at_rows.jsonl`)

Nominal, low and high bracket give identical rows below 951 C (the brackets differ only in the loss growth above it), so each level has 9 rows that are really 3 seeds x 3 identical brackets plus the levels that climb past 950 C. "Result" = saved without asking, "on request" = `autotune_az_flags_save_on_request`, "refused" = DONE but a blocking flag (not soaked, 16 h limit, checkpoint stop). Phases are means of the rows in hours (RAMP includes the candle; SETTLE and DWELL are the engine's phases).

| level | taken C | result / on request / refused (of 9) | hours (all rows) | RAMP / HOLD / CLIMB / SETTLE / DWELL | energy kWh | peak C | what ends the refused rows |
|---|---|---|---|---|---|---|---|
| default | 948 | 0 / 6 / 3 | 14.0 to 16.0 | 5.0 / 1.0 / 2.4 / 3.6 / 2.8 | 91 to 108 | 953 to 954 | 16 h limit in the dwell, not soaked |
| 022 (586 C) | 586 | 9 / 0 / 0 | 10.4 to 12.1 | 3.2 / 1.0 / 0.9 / 2.5 / 3.4 | 43 to 51 | 592 | |
| 018 (715 C) | 715 | 9 / 0 / 0 | 12.9 to 13.1 | 3.8 / 1.0 / 1.2 / 3.0 / 3.5 | 63 to 65 | 721 | |
| 010 (903 C) | 903 | 0 / 3 / 6 | 13.8 to 15.5 | 4.8 / 1.0 / 2.1 / 3.5 / 3.3 | 84 to 99 | 909 | dwell 4 h maximum, not soaked |
| 06 (998 C) | 880 to 998 | 0 / 5 / 4 | 12.9 to 15.5 | 5.4 / 1.0 / 2.3 / 3.7 / 1.4 | 83 to 108 | 886 to 1002 | 3 x 4 h settle without band ("no dwell result"), 1 x dwell max |
| 04 (1063 C) | 895 to 910 | 0 / 6 / 3 | 13.3 to 14.7 | 5.8 / 1.0 / 1.1 / 3.1 / 2.6 | 82 to 93 | 900 to 915 | dwell 4 h maximum |
| 1 (1137 C) | 929 to 938 | 0 / 3 / 6 | 15.2 to 15.4 | 6.4 / 1.0 / 1.0 / 3.2 / 3.7 | 100 to 103 | 934 to 943 | dwell 4 h maximum |
| **5 (1186 C)** | **957 to 964** | **0 / 9 / 0** | **13.6 to 15.2** | 6.8 / 0.8 / 1.0 / 3.3 / 2.5 | 92 to 105 | 964 to 969 | none |
| 6 (1222 C) | 938 to 987 | 0 / 3 / 6 | 14.9 to 16.0 | 7.2 / 0.9 / 0.8 / 3.3 / 3.5 | 102 to 112 | 944 to 993 | 16 h limit in the dwell |
| 8 (1249 C) | 959 to 964 | 0 / 7 / 2 | 13.1 to 15.1 | 7.4 / 0.7 / 0.4 / 2.5 / 3.2 | 89 to 105 | 965 to 970 | dwell 4 h maximum |
| 10 (1285 C) | 982 to 984 | 0 / 3 / 6 | 8.8 to 15.5 | 7.8 / 0.8 / 0.2 / 1.6 / 1.9 | 62 to 109 | 975 to 990 | 1 x checkpoint stop "no headroom" at 8.8 h, 5 x dwell max |

No row ends stopped or tripped: guard trips during the autotune 0 in all 198 rows. The run takes 13 to 16 h because RAMP (cold start to the checkpoint, 3 to 8 h) and SETTLE (3 to 4 h, the middle zone coming down) leave 2 to 4 h of dwell. Energy is the sum of commanded duty x the zones' power at 20 C (3582 / 3504 / 3243 W).

**Gains of the saveable results** (median, nominal and low bracket; set L Kp 0.0189 / 0.0092 / 0.0188, Ti 3444 / 8640 / 4071 s; today's bench gains Kp 0.0371 all). Levels 04 to 10 agree: Kp 0.0181 to 0.0189 / 0.0065 to 0.0075 / 0.0183 to 0.0193, Ti 2944 to 3265 / 11437 to 13645 / 2744 to 3584 s, K 1037 to 1099 / 3420 to 4075 / 1023 to 1124, tau 9700 to 10900 / 38000 to 46000 / 9100 to 12300 s. The middle Kp is 20 to 25 percent under L's. Only the bottom and top zones have a two-point loss curve; the **middle zone has none in any of the 66 saveable rows** (its result flags carry only TANGENT_L). The low levels differ: 022 / 018 give middle Kp 0.0034 / 0.0044, K 8285 / 6158 (kind QUICK), `results/tables.md`.

## 2. Firings with the result's gains (nominal supply, each result on its own bracket; `results/fire_v0_at_rows.jsonl`)

Cone error bottom / middle / top (negative = short), "finished" counts runs the executor ended itself (a plateau end counts as finished short). Same harness as `OWNERKILN3_MODEL.md` section 5 (guard 8 off, as the stock harness).

| gains from | cone 04: error, hours | cone 6: error (min to max), hours | cone 10 |
|---|---|---|---|
| level 5 (9 rows) | -0.01 to +0.09 / +0.02 to +0.08 / -0.16 to -0.08, 11.7 to 11.9 h, 0 trips | -5.9 to -0.21 / -5.8 to +0.16 / -6.3 to -0.81, 12.3 to 20.5 h | 23 to 40 h, -6.8 to -0.4 |
| default (6) | -0.05 to +0.09 / -0.03 to +0.08 / -0.20 to -0.08, 11.6 to 11.8 h | -6.1 to -0.22 / -6.0 to +0.15 / -6.5 to -0.81, 12.2 to 20.6 h | 23 to 40 h |
| 8 (7) | -0.02 to +0.28 / +0.01 to +0.26 / -0.16 to +0.12 | -6.1 to -0.21 / -6.0 to +0.15 / -6.6 to -0.81 | 22 to 40 h |
| 04, 1, 6, 10 (6, 3, 3, 3 rows) | +0.03 to +0.32 worst | stop at 1092 C in every row of 04 / 1 / 6 (-6.0); level 10: 3 of 6 reach | 04 / 1 / 6: 34 to 40 h, -0.3 to -1.6; level 10 -6.7 |
| 022 / 018 (9 rows each) | 0.00 to +0.11 / -0.11 to -0.01 / -0.14 to -0.02; 14.4 to 17.5 h; 0 trips | **0 of 18 finish: guard 4 (drift) at 17 to 28 h** | 0 of 9 (022), 2 of 9 (018) finish |
| set L (3 brackets) | +0.04 / +0.12 / -0.12, 11.1 h | **-0.26 / +0.18 / -0.84, 18.1 h** (nom; low -0.23 / +0.15 / -0.82 17.8 h; high -0.27 / +0.20 / -0.84 18.4 h) | -7.9 / -7.4 / -8.7, 17.5 h, finished short |
| bench gains B | -0.03 / +0.18 / -0.19, 10.3 h | nom: guard 4 trip at 9.6 h; low -0.25 / +0.15 / -0.86 18.4 h; high -0.30 / +0.18 / -0.88 19.1 h | guard 4 trip at 14.7 h in all three |

Cone 6 with the autotune gains reaches 1178 to 1190 C (-0.2 / +0.15 / -0.8, 20 h) in 11 of 22 low-bracket rows, 5 of 21 nominal, 2 of 20 high, and otherwise stops at 1092 C (plateau end: "finished short, no trip"). The swap experiment (default seed 0, nominal bracket, `at3_swap.txt`): the autotune gains stop at 1092 C (12.3 h); with L's Kp/Ti the kiln reaches 1183 C (18.7 h), with L's K/tau/dead time 1176 C (20.2 h), with only the middle zone's loss curve of L 1178 C (20.2 h); and set L with the autotune's Kp/Ti or its dead time still reaches (19.2 h, 18.0 h). Every single replacement flips it, so the executor's reach near 1100 C on this plant is a threshold, and the middle zone's missing loss curve (none of the 66 saveable rows has it) is one of three differences, not the proven cause: the setL firings with start 18 C or 28 C and a 1 percent supply walk (variations 1, 2) also stop short (-3.3 to -4.1 cones). One more L finding: variation 1 (start 18 C) of set L cone 04 trips guard 3 at 1.2 h in all three brackets (heat commanded off 3381 s, temperature rose; the known no-model false trip, here with the model stored).

## 3. Noise: the top thermocouple's step of 5 and 8 C (`KILN_TCNOISE_LEVEL=2,A,A,0,500,1`, constant step from 500 C)

The harness switch is the one LOGTUNE2 and TCFILT used. The real steps were seen near 949 C; onset 500 C is the more demanding choice. Best two levels by section 1: cone 5 and cone 8 (cone 8: 7 of 9). The firings run with the same disturbance.

| level | clean: on request / 9, hours | 5 C step | 8 C step | firings, 5 C: cone 04 / cone 6 | firings, 8 C: cone 04 / cone 6 |
|---|---|---|---|---|---|
| 5 | 9, 13.6 to 15.2 | 6 (3 refused: 1 dwell max, 2 relay "period too short"), 13.4 to 15.5 | 6, 12.9 to 15.4 | -0.07 to -0.05 / 0.00 / -0.22; -0.26 to -0.21 / +0.18 / -0.79 (reach, 17.5 to 19.1 h) | -0.07 / 0.00 / -0.24 to -0.22; -2.6 to -0.1 / -2.3 to +0.2 / -3.1 to -0.7 (12.7 to 17.6 h) |
| 8 | 7, 13.1 to 15.1 | 8, 13.1 to 16.0 | 6, 13.2 to 16.0 | -0.06 to +0.04 / -0.01 to +0.06 / -0.21 to -0.13; -0.27 to +0.24 / +0.13 to +0.68 / -0.83 to -0.34 | cone 04 -0.07 / -0.02 / -0.24; cone 6 -1.8 to -0.2 / -1.4 to +0.2 / -2.3 to -0.8, 1 of 6 faulted |

No autotune row trips. The disturbance moves the level taken up (cone 5: 965 to 971 C against 957 to 964; cone 8: 997 to 1011 C against 959 to 964, which is why its sample changes most), costs 0 to 3 of 9 rows at cone 5, and the top zone's cone 04 error grows by about 0.1 (-0.22 to -0.24 against -0.16 to -0.08 clean). One cone 6 firing with the 8 C step on the cone 8 gains faults (4 trips, `results/fire_v0_n8.jsonl`); the other 11 cone 6 firings finish (several short, -1.8 to -3.1).

## 4. Which rule stops it, with a trace, and two prototypes

**Trace** (default level, nominal, seed 1; `results/trace_default_cold_seed1_nom.txt`, `results/trend.json`): RAMP 5.09 h, HOLD (checkpoint) 1.00, CLIMB 2.54, SETTLE 3.83, then DWELL from 12.4 h; at 16.0 h "whole-run limit of 16 h reached in the dwell: flagged dwell result", flags `not_soaked|relay_skipped`. The middle zone's last-60-min duty trend per 2 h at 60 / 90 / 120 / 150 / 180 / 210 min of dwell: -13.3 / -9.3 / -10.1 / -7.2 / -4.7 / -4.3 percent (bottom and top +0.8 to +2.0); the second chance (from 120 min, floor 3 percent, `AZ_DWELL_SECOND_TREND_FRAC`) never accepts, and the stationarity test of today's rule (two windows within 2 percent, u_inf converged) fails with it. The accepted rows are the ones where the middle zone happens to be at -3 to -7 percent at a check. Other refused rows (`results/trend.json`): cone 010 seed 1 (dwell max, -4.7 to -15.2), cone 6 seed 0 (16 h, -5.4 to -12.4), cone 8 seed 2 (dwell max, -4.6 to -14.0). So the rule that stops it is the dwell stop rule with its 3 percent second-chance floor, then the dwell maximum (4 h) or the 16 h cap; on this plant the creep is -4 to -15 percent per 2 h at every check up to 4 h, against -15 to -19 on ownerkiln2 (`ATPLAN_SOAK_STUDY.md`) and a real kiln that the decoded 2026-12-25 run shows flat after 130 min (`ATDWELL2_STUDY.md` section 10).

Not re-proposed (ROADMAP: measured and rejected): lower checkpoint, a soak condition before the hold clock, the test at the checkpoint temperature (ATPLAN-SOAK a / b / c, -15 to -19 percent creep: 0 of 8 results), settle shortening (ATSETTLE: saves nothing on the real run), the 3 C band entry rule (ATOK2), floor 2 versus 3 percent (ATDWELL2 section 8). What ownerkiln3 changes: the creep is now 4 to 15 percent, so a floor of 6 to 12 percent can accept rows the 3 percent floor cannot; the ATDWELL2 floor decision was made on e3q gates and the real run, never against a floor above 3 percent.

Prototypes (scratch, env knobs in `autotune_engine_allzones_fit.c`, patch text `at3_proto_sc.patch.txt`, reverted; same sources, knob unset = the build of section 1):

| prototype | ownerkiln3 saveable rows (of 81: 9 levels x 9) | mean hours (all rows) | cone 04 / 6 / 10 of the newly accepted rows (22 / 16 firings) | e3q (759 runs, 26 presets) | one-zone kiln |
|---|---|---|---|---|---|
| P1 constant floor 0.10 (`KILN_AT3_SCFRAC`) | 45 -> **67** | 14.41 -> 13.99 | cone 04 -0.04 to +0.24 / -0.03 to +0.23 / -0.19 to +0.08, 22 of 22 finish, 0 trips (accepted before: -0.05 to +0.31) | 23 runs changed, 21 shorter (best -1.00 h), 2 longer by +0.30 h (`big_uncoupled`), no state change; verdict 4441 of 4442: the listed shift `asym_unc_toploss K_i` no longer hits (an entry to remove, an improvement) | 8 of 8 rows identical (the second chance needs 2 or more zones) |
| P1' constant floor 0.06 | 45 -> 60 | 14.20 | not run | 21 runs changed, 19 shorter, 2 longer +0.30 h; same gate note | not run |
| **P2 floor rising from 0.03 at 120 min to 0.12 at 240 min (`KILN_AT3_SCRAMP`)** | 45 -> **61** | 14.24 | -0.05 to +0.24 / -0.03 to +0.23 / -0.20 to +0.08, 16 of 16 finish, 0 trips | **14 runs changed, all shorter** (best -1.00 h), no state change, **verdict PASS 4443 of 4443** | 8 of 8 identical |

Per level (P1 0.10): default 6 -> 9 of 9, cone 04 6 -> 9, cone 1 3 -> 9, cone 6 3 -> 7, cone 8 7 -> 9, cone 5 9 -> 9, cone 06 5 -> 5, cone 10 3 -> 4 (`results/proto_tables.md`). Residual error of the creeping zone that is accepted: about floor x q / 2 h of its hold duty (ATDWELL2 section 9), up to 12 percent x 3 h / 2 h = 18 percent low K in the middle zone for q 3 h; the firings above show no such cost (cone 04 +0.24 at most on the middle zone, the same size as the rows accepted before). Recommended for a decision (size S, not built): **P2**, because the early-hours acceptance rule stays at 3 percent and the e3q suite is untouched in state and gates; P1 saves 0.4 h more and accepts 6 more rows but leaves one e3q shift entry to re-rule. Neither makes the middle-zone loss curve appear (section 2), which is the larger lever for cone 6.

Not measured as an engine change: giving a zone without a two-point refit the loss curve of its neighbours (section 2's swap is by hand on stored values).

## Risks and what was not measured

- All of this is the sim; the plant's middle-zone creep (4 to 15 percent per 2 h) is probably slower than the real kiln's (flat after 130 min), so the refusals may not repeat on the kiln, and the real kiln's first response is 3x slower than the sim's, so RAMP may be longer than 3 to 8 h (the 16 h limit can then end more runs).
- Seeds are power x0.98 / 1.00 / 1.02, not noise seeds; three seeds per cell, 9 rows per level (the 9-row differences between levels are not statistically firm, see answer 3).
- Levels not run: cones 021 to 019, 017 to 011, 09 to 07, 05half to 2, 3, 4, 5half, 7, 9, 11 to 14 (11 levels run: default, 022, 018, 010, 06, 04, 1, 5, 6, 8, 10). Volume-only entry (without gains) was not run: with set L entered the rows were identical, so the volume alone cannot change them either, which was not tested separately.
- The relay stage never ran in any saveable row (skipped for time or the budget level), so no relay-based gains were measured on this plant; the stored result is the hold-only (SIMC) set, kind SKIPPED or QUICK.
- Firings: guard 8 off (the stock harness), cone 10 is far outside the plant's reach; no witness cones; the cone 6 reach is a threshold (section 2) and one firing set (start 18 C / 28 C, 1 percent supply walk) stops short with set L as well.
- Noise: constant 5 and 8 C steps from 500 C on the top zone, not the real series (steps while heating only, from the TCNOISE study), noise also on the firing.
- No kiln, no flashing; the scratch patches `at3_stored.patch.txt` (entering stored settings in `sim_autotune_m1.c`) and `at3_proto_sc.patch.txt` were reverted in the worktree after the builds.

## Method

`at3_run.py` runs the host exe `kilnctl_host_tests_sim_tube_study` (`KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=5`, `KILN_TUBE_REAL_STOP=1 KILN_G1AT_ATONLY=1 KILN_TUBE_KILNMAX=1355 KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1 KILN_TUBE_TL=1`, `KILN_TUBE_TTEST` the cone temperature of `cone_table.c`, `KILN_TUBE_PWR` 0.98 / 1.02 for seeds 1 / 2) and classifies each run with `ownerkiln_rows.py` (`storable_class`: the firmware's own accept rule); firings through `kilnctl_host_tests_sim_realexec` (`RX_VARIANT=5`, the h10 profiles 14 / 15 / 16, gains = the autotune's `RXZ` lines plus L's profile lines). Builds through `build_host_tests.ps1 -Only` into scratch directories. Scripts: `at3_tables.py`, `at3_make_tables.py`, `at3_fire_tables.py`, `at3_cmp_proto.py`, `at3_trace.py`. About 2000 simulated runs: 198 + 36 + 36 + 243 autotune rows (clean, noise, prototypes), about 1500 firings, 24 one-zone rows, 4 e3q runs (759 run lines each).
