# HOLDCAP: a healthy firing that over-fires after the hold-back cap (2026-12-27)

Host simulation only (sim_realexec, real executor and guards), not kiln-verified. Base = origin/dev c09b941f0. Data: `docs/sim/data/holdcap/`.

## Answer

1. **Cause.** The cap itself works. What fails is the +0.30 cone lead cap after it. The cap releases the weak zone (the top, 5 to 6 cones short, mask 4). The bottom then becomes the next hold-back candidate, and the middle is a remembered candidate too. A few hours later the post-release judging has `wmask = 7`: every zone is "weak", so there is no lead and `wzr_forecast` returns E invalid. That is deliberate only when a programmed cool follows the peak (endrule4); these profiles end in a free cool. With E invalid the +0.30 rule has nothing to judge, the hold-heat end is off (any release or candidate switches it off), and the over-fire bound of LEADBACK needs a deferred verdict. Only the plan's time end remains, and the middle ends +0.40 to +0.77.
2. **Fix (small).** With no lead, no programmed cool and two or more participating zones, E is the hottest laggard's excess (coast included) and ONLY the lead cap may act on it (never the equal miss: a zone is not compared with itself). `wzr_forecast_lag_lead()`, `wzr_decide_in_t.e_lag_only`, 3 lines in `weak_release_exec_tick`. The end uses the existing lead-cap reason, finished short, no fault.
3. **The cap is right.** Doubling it (stretch 200 percent) added 7.0 h on average (21.3 to 28.3 h) and moved the weak zone only from -0.80 to -0.70 cone; no row reached the band. At the cap the weak zone is 5.7 cones short, it cannot be caught in the time left. A 20 to 30 h firing is no reason to lengthen it: the cap counts hold-back time (about 9.4 h), not the length of the firing. Left as it is.

## Gate result (all rows: base against fix, `cmp.py`)
| set | rows | changed | zones over +0.35 base -> fix | new fault | state change |
|---|---|---|---|---|---|
| ownerkiln3 ordinary results (default, 5, 018, 022; cones 04, 6, 10; holds 0 to 180; 3 plant variations) | 210 | 28 | 19 -> 0 | 0 | 0 |
| plants ok2, ok2 weak top, ok3, one-zone, size_6h_3z, size_90min_3z, large weak top; cones 04, 6, 10; holds 0 to 180; power 100, 95, 90 | 182 | 21 | 11 -> 1 (unchanged, see below) | 0 | 0 |
| late middle weld 1050 to 1170 C (cone 6, holds 30, 60, 3 variations) | 96 | 5 | 2 -> 0 | 0 | 2 (ended by a guard, FINSHORT) now end by the lead cap, FINISHED |

Worst before: ownerkiln3 +0.77 (t1000 default_2, 30 min, variation 1), size_6h_3z cone 6 60 min +1.50 (all zones) and 30 min +1.34, cone 04 hold 30 +0.82. After: at most +0.28 (the lead cap's own forecast). End time: 0.1 to 4.1 h earlier on changed rows (the over-fires ran the whole hold). The +1.16 of the review is a scaled MIDCURVE result, not on dev, so it could not be run; with ordinary results the weld rows over +0.35 on dev were 2 (+0.43 at most), now none.

Not bit-identical: 24 of the 54 changed rows are rows in which the base did NOT reach the cap (base reason 0, 1, 2, 7, 8). The same hole exists without a cap: size_6h_3z has every zone a laggard from the start (+1.5 over-fire with reason 0). Those are cured too, which is why I did not limit the rule to after a release. The other changes in that group are 0.01 to 0.04 cone and under 0.1 h (the rule's evaluation cadence is every tick near the cap). All other 434 rows are identical in state, cones and hours.

Colder than the base by more than 0.1 cone where the base was not over +0.35 (the gate's exception clause): 3 rows, all on the weak zone that the cap already gave up (it ends -0.6 to -0.95 either way): t1000 default_2 60 min -0.64 to -0.76; weld 1100 -0.82 to -0.95; weld 1170 -0.62 to -0.77. The hot zone ends +0.19 instead of +0.27 to +0.34: the lead cap fires on its forecast 0.30 and the real end value is 0.11 lower (the rule's existing margin, coast and 0.02 floor). Trade in numbers: hot zone +0.31 -> +0.19, weak zone -0.64 -> -0.76. Both zones are inside or outside the band as before; nothing crosses.

Remaining over +0.35 in the gate: one-zone ok3_1z, cone 6, hold 0: bottom +0.59 (reason 0, no weak-zone event, identical on base). Not this package; it is the one-zone plant's own result and needs its own row.

## Trace (t1000 default_2 autotune, cone 6, 30 min hold, variation 1; PHASE and WZRCOMMIT lines)
- seg 1 (60 C/h to 1201 C) starts at 42947 s, every zone 6.3 to 6.8 cones under the plan (heat work 2 percent of the plan).
- Cap: 54523 s (15.1 h), held 33793 s of cap_s 33792, E -4.98, S +5.69, mask 4 (top). Reason 3. Then the bottom is a candidate from held 60 s; the middle is remembered.
- 71300 s: the hold starts (ramp lock held the schedule 14.4 h). Eval at held 17460 s: E +0.02, S 0.50 (bottom candidate). Then bottom caught up and left, middle joined: `wmask 7`, E invalid, S 0.93 falling to 0.44.
- Ends possible: hold-heat end (needs no release and no candidate this run: off), +0.30 rule (E invalid: off), equal miss (E invalid), plan end (acted at 76305 s). End: bottom +0.39, middle +0.77, top -0.21 (heat work 127, 159, 88 percent of the plan).
- Fixed build: lead cap at E 0.30, the middle ends +0.18, 20.41 h instead of 21.20 h.
Rows reproduced: t1000 default_2 30 min +0.77; default_0 and default_2 60 min +0.52 and +0.54; 5_1 30 min +0.68. The review's two named rows (default_0 30 min v2 +0.50, default_1 60 min +0.41) did not come out with the same gains (default_1 of the base tag is refused as a result; the review's own result files were removed); the same family over-fires on 19 rows.

## Cap study (question 3), 48 firings each, cone 6, 30 and 60 min, 3 variations, default and 5 results, fixed build
| stretch | mean hours | mean coldest zone | over +0.35 | trips |
|---|---|---|---|---|
| 100 percent (production) | 21.3 | -0.80 | 0 | 0 |
| 200 percent | 28.3 | -0.70 | 0 | 0 |

## Review 1 follow-up (2026-12-27)
- **Second path (M2).** Many cured rows end by the equal miss (reason 1), not the lead cap (reason 2): a valid E switches on `near_eval`, so the rule looks every tick, and the first short moment with one laggard and the others as leads ends the hold. It needs E >= S and E >= 0 (the hottest zone is at the plan) and lands at +0.00 to +0.08 in most rows, +0.26 in one. On base that moment was usually missed (one look per 60 s). Do not slow the evaluation without re-running the gate.
- **User text (M1).** The lead-cap end names only the zones still short of the plan (`wzr_forecast_short_mask`); with none short the web page (live and after a reboot) and the LCD (live and after a reboot) say every zone already had the heat work of the cone, not a fault. Before: all three zones were named as "could not keep up", also on healthy kilns.
- **Cost (L3).** Where this end comes 3 to 15 min before the LEADBACK end (reason 8), the page text of reason 2 carries no thermocouple hint ("a thermocouple that reads low gives the same picture"). Seen in 3 rows (weld at 1100 and 1170 C; ownerkiln3 with the bottom reading 25 C high). Not fixed: the hint needs the deferred flag carried into this end, more than a few lines; the end itself is unchanged.
- **LOCKEDGE.** This fix cures the LOCKEDGE rows (row added by the pause package `pauselim_b17ski`): cone 10 with a 1800 s pause at 600 C +1.53 to +0.26, at 1000 C +1.92 to +0.26, cone 6 hold 30 with a 60 s pause at 1100 C +1.08 to +0.28.
- **Found, not from this package.** GLAZEHOLD-G1: ownerkiln3, cone 6 hold 20, then a 90 min hold at 1140 C: guard 1 faults a healthy kiln (also on dev). ONEZONE-OVER: one-zone ok3, cone 6 hold 0 ends +0.59; a small rule for one zone (after 300 s of schedule stretch judge that zone by the +0.30 cap) gave +0.19 and needs fault rows. Both are ROADMAP rows.

## Files and checks
Code: `profile_executor_weak_release.c/.h`, `profile_executor_ramp_assist.c` (1 line), tests `test_weak_release.c` (new pins, one old pin changed) and `test_profile_executor_prestart.c` (the all-remembered, no-cool case now ends by the lead cap); docs GUARD_TEST_MATRIX (KilnFW) and SAFETY_CASE.
- `sim_realexec` self-check (3000 s timeout): all passed (0 failed).
- Host tests: `test_weak_release` (main exe) and `test_profile_executor_prestart` pass. The full tier in the negtest copy timed out at 300 s on sim_realexec, sim_at_m1, sim_at_e3q and sim_tube_study (load, not failures; rerun with a 2900 s timeout: all three pass).
- Target build (kilnfw-build OK, 460 s): `.dram0.data` 0x6122 = 24866 B (ceiling 25000); `check_stack_margin_baseline.ps1` passes (it grades the stored capture only; no new stack arrays, 1 double in `wzr_forecast`, the flag is a static bool).
- Negtest (`tools/negtest.ps1`, `neg.json` in the scratch folder): 4 mutations (equal miss allowed for the lag-only E, flag never set, no lag lead, one participating zone counts as a lead) all CAUGHT by `test_weak_release`; real tree unchanged. The executor line (`din.e_lag_only = ...`) is pinned by the sim_realexec rows, not by a unit test.
