# ATPLAN-SOAK: does a lowered autotune level start its hold unsoaked, and what helps

Study of 2026-12-26, host simulation only, no shipped firmware change, no kiln access of any kind. Base: origin/dev b3d78eb3d plus the ATDWELL-A branch (its reviewed state of 2026-12-26, cherry-picked; the commits already on dev were skipped) plus the ATOK2 3.0 C band hook (`data/atok2/atok2_proto_hooks.patch.txt`, hunk 3 left out), exactly the engine of `ATFINISH` / `ATOK2_STUDY.md`. The prototype hooks of this study are patch text only (`data/atplan/atplan_hooks.patch.txt`, which also contains the band hook and the e3q level knob; default off, nothing committed in firmware). Scripts and results: `docs/sim/data/atplan/`.

## Answer in plain words

1. **The premise needs one correction.** On ownerkiln2 the stated cone 6 run is NOT lowered by the checkpoint plan in this tree. The run flags are 0x10A44 (HR_FIRED, no T_TEST_PLANNED 0x4000000): the checkpoint estimate (15.5 h) fits the 16 h cap, so no plan is made; the climb then starts from a checkpoint at 922 to 927 C and the climb detector / headroom rule ends it after about 1 h at 981 to 982 C (cone 10: at 1023 to 1027 C). So "plan lowering" in the problem statement is a climb-detector lowering here. The planned path (`T_TEST_PLANNED`) does occur on e3q presets (table 3) and finishes there.
2. **Soaking is not the whole story, and none of the three candidates rescues the lowered ownerkiln2 runs.** (a) a lower checkpoint (start estimate cap at 12 h): 0 of 8 runs give a result. (b) a soak condition before the hold clock (3 % per 2 h trend on every zone's delivered duty): 0 of 8, the run now ends "the zones did not settle within 4 h" (no dwell at all). (c) taking the test at the checkpoint temperature itself with its hold continued: 0 of 8 (922 / 970 C, dwell still 4 h not soaked). The middle zone's hold duty keeps falling at every level and every starting point on this plant: about -17 to -19 percent per 2 h in the last 60 min at all checks from 90 to 240 min (table 4). A longer soak before the clock does not end it either (b).
3. **The second chance (ATDWELL-A) alone does not rescue the lowered runs, and it does not accept creeping values there**: on all four brackets the last-60-min trend of the middle zone is -15 to -19 percent per 2 h at every check from 90 to 240 min of dwell, against a 3 percent floor, so it refuses every time (table 4). The wrong-result risk is not in the second chance but in TODAY's rule, see 4.
4. **The explicit 981 C run's 90 min stop does accept a creeping zone.** At its accept the middle zone's last-60-min trend is -18.9 percent per 2 h (nominal; asrun -18.2, the same size at 90 min on cone 10 explicit 1285 C -17.2): the stored middle K 2154 C rests on a hold duty of about 0.46 that the unsoaked plant of the planned run shows still falling to 0.37 after 4 h. The planned run's middle duty at 4 h (0.37) is an upper bound of the true steady duty, so K_mid = (T_test - T_amb) / u is at least about 17 percent too small at the stop (K = 2154 vs at least 2590). The cone 04 / cone 6 firings with those gains still land within -0.07 / +0.12 / -0.07 cone (table 2): the middle zone is the largest error (+0.12). The accepted-creeping risk applies to explicit levels, which are stated levels the kiln reaches today, so it is today's behaviour, not new.
5. **Recommendation: none of (a), (b), (c) is built.** The simplest change that could be right is no change to the planning, and to treat the shared cause, the middle zone's slow fall on ownerkiln2, as the thing to settle (ruling or a real-kiln fact), see "What I could not settle". Cost of each hook on healthy runs: (b) and (c) fire only on a lowered run (HR_FIRED / PLANNED / the predictor), a stated level the kiln reaches runs byte-identical; (a) fires from the start estimate and moves the checkpoint of every run whose honest estimate is over the threshold, so it is NOT neutral for a kiln that reaches cone 6 in 14 h.

## Measured and simulated are kept apart

Everything below is the sim (plant ownerkiln2, the large one-zone plant, e3q presets). None of it is a kiln measurement. The real run's own facts (`ATDWELL2_STUDY.md` section 10: the second chance accepts at 130 min on the decoded delivered series, middle 0.3384) say the real kiln's middle zone is flatter than the sim's (OWNERKILN2_MODEL.md says the sim middle zone is slower than the real kiln), so every refusal below may not repeat on the kiln. Truth for ownerkiln2 does not exist (no oracle for the 8-node plant): K and gains are compared with the explicit run and with the firings (cone error), K_i error against truth only where the harness has an oracle (one-zone plant and e3q presets).

## Table 1: the reproduction, ownerkiln2 (3 zones), band 3.0 C, power x1.00 (`data/atplan/res_base.json`, `res_base_expl.json`, scripts `h1.py`, `h2.py`)

Checkpoint = mean reading at the checkpoint tick; "dwell entry" = the DWELL phase start; soak = the stop rule's own verdict (relay measured = accepted and stopped at 90 min; not soaked = ran to the 4 h maximum); relay = relay ticks.

| bracket | stated | checkpoint C at (s) | level taken | dwell entry (s) | end / total h | relay | K_i err, gains |
| --- | --- | --- | --- | --- | --- | --- | --- |
| nom | cone 6 1222 | 927 at 26301 | 982 (HR_FIRED) | 33661 | not soaked, 13.27 h | 0 | no result |
| low | cone 6 | 927 at 26301 | 982 | 33791 | not soaked, 13.30 | 0 | no result |
| high | cone 6 | 927 at 26301 | 981 | 33601 | not soaked, 13.25 | 0 | no result |
| asrun | cone 6 | 927 at 25731 | 981 | 33131 | not soaked, 13.12 | 0 | no result |
| nom | cone 10 1285 | 973 at 28561 | 1025 | 35791 | not soaked, 13.86 | 0 | no result |
| low | cone 10 | 973 at 28561 | 1027 | 35931 | not soaked, 13.90 | 0 | no result |
| high | cone 10 | 973 at 28561 | 1023 | 35941 | not soaked, 13.90 | 0 | no result |
| asrun | cone 10 | 973 at 27991 | 1024 | 35291 | not soaked, 13.72 | 0 | no result |
| nom | explicit 982 | 749 at 18871 | 982 | 33781 | accepted at 90 min, 11.31 | 1829 | K 1198 / 2154 / 1178 |
| low | explicit 982 | 749 at 18871 | 982 | 33721 | accepted, 11.36 | 2069 | |
| high | explicit 981 | 750 at 18841 | 981 | 33081 | accepted, 11.36 | 2709 | |
| asrun | explicit 981 | 748 at 18491 | 981 | 33351 | accepted at 100 min, 11.45 | 2149 | |
| nom | explicit 1025 | 781 at 20071 | 1025 | 36411 | accepted, 12.06 | 1919 | |
| low | explicit 1027 | 782 at 20131 | 1027 | 36271 | accepted at 100 min, 12.13 | 1689 | |
| high | explicit 1023 | 779 at 20011 | 1023 | 36521 | NOT accepted (4 h, not soaked), 14.06 | 0 | none |
| asrun | explicit 1024 | 780 at 19521 | 1024 | 35761 | accepted, 11.89 | 1929 | |

The stated runs hold the checkpoint from 26301 s to 29174 s and then climb about 1 h (to the settle at 32761 s, only 55 C); the explicit runs climb 2.8 h (240 C). The explicit run at cone 10 high is also not accepted: the acceptance of a 90 min dwell is not a property of the explicit start but of the plant bracket.

## Table 2: firing with the explicit run's gains (cone error bottom / middle / top; `fire.py`, sim_realexec)

Nominal explicit 982 C: cone 04 finished in 11.1 h at -0.07 / +0.03 / -0.01, cone 6 in 13.7 h at -0.06 / +0.12 / -0.07, 0 trips. The stated runs have no gains (table 1), so no firing exists to compare; the candidates below have no gains either.

## Table 3: the large one-zone plant and e3q presets (stated cone 6 / cone 10; `data/atplan/e3q_base_runs.txt`, `res_base.json`)

One-zone ownerkiln2 (KILN_ONEZONE=1; the second chance needs two or more zones, so it does not apply): stated cone 6 nominal: DONE 13.23 h, level 1117 C (detector), dwell 5400 s, relay 2609 ticks, K_i err 0.002, w_i err 0.000; low 12.83 h err 0.006 at 1124 C; high NOT DONE (11.62 h); cone 10: nominal NOT DONE, low 12.97 h err 0.003 at 1134 C, high NOT DONE. So on the one-zone plant the stated level is lowered by the detector to 1114 to 1134 C, the run climbs on and finishes with a correct result whenever it finishes (K_i error 0.2 to 0.6 percent); the failures are "NOT DONE" runs, not unsoaked ones.

e3q presets (noise-free supply seeds 1 to 3, e3q oracle): size_20min_1z and size_90min_3z reach stated 1222 and 1270 C, results at the stated level in 12.1 to 14.6 h, K_i err 0.008 to 0.049; size_3h_3z (and _b20) reach 1222 / 1270 (12.8 to 15.5 h, K_i err 0.003 to 0.038). The two weak ones are planned: size_3h_3z_pwr0p7 at 1222 is planned to 1034 / 1110 / 1049 C (T_TEST_PLANNED) and finishes in 14.3 to 15.3 h with accepted results (K_i err 0.010 / 0.040 / 0.016); at 1270 it stops at the checkpoint (no headroom or over 16 h), as today. size_6h_3z at 1222 is planned to 1133 / 1081 / 1057 C, finishes in 14.7 to 16.0 h with K_i err 0.014 / 0.067 / 0.038 (seed 2 is over the 5 percent gate: a planned level has a larger K error than a reached one); at 1270 it stops at the checkpoint (seed 1) or is planned to 1051 / 1032 C (K_i err 0.031 / 0.015). So on the e3q presets the planned lowering works and ends inside the cap with a result; the ownerkiln2 3-zone lowering is the exceptional case.

## Table 4: what the second chance would see (`data/atplan/second_chance_trend_planned.txt`, `..._explicit.txt`, `q3b.py`)

Least-squares slope of the commanded duty over the last 60 min of dwell, carried over 2 h, percent of the window mean, per zone (bottom / middle / top). The built floor is 3 percent. The commanded duty is the series of the sim log; ATDWELL2 section 10 shows the engine's delivered series differs by a few percent on the real run, but on a plant-driven sim the two are the same loop.

| stated 1222 planned (nominal) | 90 min | 120 | 150 | 180 | 210 | 240 |
| --- | --- | --- | --- | --- | --- | --- |
| bottom | +3.8 | +4.7 | +4.5 | +4.3 | +4.1 | +4.2 |
| middle | -19.3 | -17.1 | -17.0 | -16.6 | -18.7 | -16.9 |
| top | +2.5 | +3.8 | +3.5 | +4.2 | +3.0 | +3.4 |

Low / high / asrun brackets: middle -14.9 to -19.0 at every check; bottom and top +1.4 to +5.1. Second chance verdict: refuses at every check on all four brackets (middle never under 3 percent). The explicit nominal run at its 90 min accept: bottom +4.2, middle -18.9, top +2.5; explicit cone 10 high (not accepted): middle -15 to -23 for 4 h.

## Candidates (prototype hooks, `data/atplan/atplan_hooks.patch.txt`, all default off)

- **(a) `KILN_ATPLAN_A=<hours>`:** at the start, when the honest start estimate at the stated level is over that many hours, T_cp is taken from the highest level whose estimate is within it. A = 12 h: T_cp falls to about 0.75 x the fit level, the detector then ends the climb at 913 C; 0 of 8 runs have gains (13.0 to 14.25 h, dwell 4 h not soaked, "the stated level" no longer matters: all eight rows land at 913 C). It also moves the checkpoint of any kiln whose estimate is over the threshold, so it breaks "a stated level the kiln reaches behaves exactly as today".
- **(b) `KILN_ATPLAN_B=<percent per 2 h>`:** after a lowering (HR_FIRED or PLANNED) the dwell is entered only when every zone's delivered duty trend over the last 60 min (six 10 min means) is under the floor. At 3 percent: 0 of 8 runs have gains (12.9 to 13.7 h), all end "the zones did not settle within 4 h of the hold at T_test: no dwell result", because the middle zone never gets under it. It fires only on a lowered run, so a reached level is untouched.
- **(c) `KILN_ATPLAN_C=<C>` and `KILN_ATPLAN_R=<C>`:** C replaces a PLANNED level less than that above T_cp by T_cp itself (does not trigger on ownerkiln2: no plan is made there). R predicts the reach from the checkpoint's hold duty (u(T) = u_cp x ((T - T_amb) / (T_cp - T_amb))^1.5, reach where the hungriest zone passes 0.9; the checkpoint's own hold-duty curve is absent on this plant, has_curve 000, so no curve fit could be used) and takes the test at T_cp when the reach is less than R above it. The reach on ownerkiln2 is 1029 C at stated 1222 (T_cp 922), 1052 C at 1285 (T_cp 970), 1015 C at 1105 (T_cp 835). R = 120 C: tests at 922 / 970 C, 0 of 8 runs have gains (13.5 to 14.2 h, 4 h not soaked); the zones are as unsettled at T_cp after a 1 h hold as at 982 after the climb.

Result: **no candidate ends inside the 16 h cap with a correct result on ownerkiln2**, because the unsoaked test is not the only blocker; the plant's middle zone creeps at every level.

## What I recommend

Do not build (a), (b) or (c) on this evidence. If a candidate must be picked later, (c) with the R predictor is the cheapest in minutes (it saves the climb after the checkpoint, about 1 h, and lowers the test to the checkpoint), but it does not produce a result here. The real kiln's decoded run shows the middle zone accepts at 130 min on the second chance, so the sim middle zone is probably too slow; the open question is therefore the plant, not the engine. Cost on healthy runs: (b) and (c) 0 minutes (they do not fire on a reached level); (a) is a replan of the checkpoint on every kiln over the threshold, its cost is a lower checkpoint (earlier but less informative, per `ATLOW_STUDY.md`) and was not measured on the e3q healthy presets. Risk: (b) can turn a lowered run that today ends at 4 h "not soaked" with a flagged dwell result into a run with no dwell result at all (the refusal now comes from the settle phase), which is worse for the owner in the real kiln only if the real kiln creeps like the sim.

## What I could not settle

- No truth for ownerkiln2's K and gains: the explicit run's K_mid 2154 against a creeping duty is judged only by the planned run's later duty (at least 17 percent low) and by the firings (+0.12 cone). A long-hold run of the plant (open loop at 982 C for 8 h) would give the steady duty; the engine's dwell minimum is compiled in, so I did not make one.
- Whether the real kiln's middle zone behaves like the sim's: only the real log can say (ATDWELL2 section 10: accepted at 130 min on the real series).
- e3q with the hooks: the e3q harness runs with the hooks default off here; candidate runs on the planned presets (size_6h_3z, size_3h_3z_pwr0p7) were not made, so the cost and risk of (b)/(c) on the planned path are unmeasured.
- The one-zone plant was only measured at baseline (the second chance does not apply to it); no candidate was run on it.
- Cone errors of a cone 04 and cone 6 firing with a candidate's result: none exists (no candidate gives a result), so the table has only the explicit run's firing.

## Method and limits

Builds `sim_tube_study` (b1 baseline with the band hook, b2 with the ATPLAN hooks) and `sim_realexec` and `sim_at_e3q` through `build_host_tests.ps1 -OutDir C:\wt\atplan_scratch\<b>` (the gate slot only while compiling). Plant ownerkiln2 variant 4, brackets nom / low / high / asrun, power x1.00 only (the harness has no seed knob; the power variations were not run), KILN_TUBE_TTEST 1222.2 (cone 6) and 1285.0 (cone 10), 8 processes in parallel, wizard settings only, band 3.0 C (`KILN_ATOK_BAND=3`) on every row (without it no ownerkiln2 row ever enters the dwell, ATOK2 section Q1). The e3q level is set by a new env knob (`KILN_ATPLAN_TTEST`, in the patch). All hooks use getenv in engine code: test code only, never for the firmware.
