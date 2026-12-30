# MIDCURVE: why the middle zone gets no loss curve in the all-zones autotune, and what a curve would buy

Host simulation only (2026-12-27; base origin/dev `6a364fb49`). No kiln, board or kiln address was touched. Plant `ownerkiln3` (variant 5, nominal bracket; `OWNERKILN3_MODEL.md`), autotune seeds 0 to 2, wizard settings, candling No. Every number is a sim number. Data, scripts and the prototype patch: `docs/sim/data/midcurve/`.

## The answer first

1. **The cause is the unsettled checkpoint hold, not the coupling, except below about 715 C.** At the checkpoint the end zones' duty is within 5 percent of the plant's true steady duty, but the middle zone's is 2 to 8 times too high: 0.110 against a true 0.014 at 586 C (T_cp 445 C), 0.153 against 0.046 at 715 C, 0.227 against 0.108 at the default level (T_cp 717 C), 0.31 against 0.19 at cone 5 (T_cp 895 C). The dwell duty is only 10 to 16 percent high (0.250 against 0.215 at 948 C). With the true checkpoint value the two-point refit would be accepted at the default level, cone 5 and 1000 C (true ratio 0.50 / 0.85 / 0.51 inside the bounds 0.43..0.75 / 0.80..0.93 / 0.42..0.75) and refused at 586 and 715 C (true ratio 0.23 and 0.43 against lower bounds 0.48 and 0.46): there the middle really is more convex than a radiative curve, because the end zones feed it as much heat as its own element does (the plant's own coupling: the middle reading rises 482 C per unit of the bottom duty and 482 C per unit of its own at 586 C; 355 and 352 at 950 C).
2. **A loss curve cannot be formed from the heat balance of the whole kiln with data the engine has.** The sum of the three duties carries the same unsettled middle duty (0.833 against a true 0.750 at the 586 C checkpoint), "total minus the end zones' curves" is algebraically the middle zone's own two-point fit again (identical numbers to today in all 15 runs), and one shared curve shape mis-states the middle: its share of the kiln's heat grows from 5.7 percent at 586 C to 11 percent at 950 C and 14 percent at 1186 C (true duties 0.061 / 0.216 / 0.371 at 586 / 950 / 1186 C against a shared-shape 0.061 / 0.20 / 0.27). Errors of the middle duty against the plant, mean of the runs at a low test level (586 or 715 C) and at a hot one (883 to 1000 C), at 586 / 715 / 950 / 1186 C: constant K (today) +35 / -7 / -38 / -55 percent and +146 / +71 / +14 / -17; shared total shape +35 / -7 / -37 / -54 and +119 / +57 / +14 / -7; the end zones' mean shape +30 / -3 / -25 / -34 and +87 / +41 / +14 / +4; **a purely radiative curve through the dwell point +12 / +11 / +30 / +54 and -1 / -2 / +15 / +36** (the only one that predicts the low levels, and it over-predicts upward; it is an assumption that the middle is as convex as the fourth-power law allows, not something the data say).
3. **What a curve buys (ownerkiln3, firings with the autotune gains, middle zone's curve replaced, nominal supply).** The radiative curve (call it C4) turns the cone 6 firings of the 586 and 715 C results from 0 of 6 finishing, 6 with guard 4 trips and -3.0 to -5.0 cone short (as `ATLOW_STUDY.md` section 14) into 6 of 6 finishing, 0 trips (5 of 6 reach the cone), -0.21..-0.17 / +0.12..+0.15 / -0.78..-0.71 cone at 586 C (19.6 to 23.7 h) and -5.7..-0.2 / -5.6..+0.2 / -6.1..-0.8 at 715 C (13.4 to 21.7 h, two rows stop short at the plant's 1092 C plateau, none trips); the cone 04 firings tighten (586 C: +0.06..+0.08 / +0.09..+0.12 / -0.11..-0.08 against +0.05..+0.10 / -0.04..-0.01 / -0.09..-0.03, 11.5 to 12.0 h against 14.8 to 16.5 h). At the default, cone 5 and 1000 C levels (8 saveable rows) cone 6 reaches 1186 C (-0.25 / +0.15 / -0.83 cone, 18 to 21 h) in 4 of 8 rows today (the other 4 stop at 1092 C after about 12 h, finished short, no trip), in 6 of 8 with the shared total shape, 7 of 8 with the end zones' shape and 8 of 8 with the radiative or the half-and-half curve; cone 04 is the same within 0.05 cone (radiative: middle +0.11 against +0.08 at worst); cone 10 reaches in 3 of 8 rows today (-0.4 cone, 25 to 39 h; the plant cannot really do cone 10), 2 with the total shape, 1 with the end shape and 0 with the radiative curve, all others finish short with no trip. ownerkiln2: all 15 autotune rows end refused (4 h dwell without settling), so there is no result to fire. The presets `size_6h_3z` and `size_90min_3z`: the e3q runs give every zone a two-point curve at T_test 1105 C (15 of 15 runs), so a rule that only acts when the refit is refused changes nothing there (bit-identical, not fired).
4. **Nothing was built, because a low-level result cannot be saved at all.** The middle zone's K at the levels where the curve would act is 8285 (586 C), 6158 (715 C) and 5327 (800 C) C per duty, and Accept refuses any K over `ZONE_MODEL_K_MAX` = 5000 (`autotune_az_bounds_inl`, whole set refused with `AZ_ACC_OUT_OF_BOUNDS`; pinned by `test_autotune_az_accept.c` "an out-of-bound value refuses the whole set", K 6000); 6 of 6 low-level rows are over it, 0 of 9 hotter rows. The loss store has the same bound for the K at the curve's top temperature (`zone_loss_params_valid`, `ZONE_LOSS_K_MAX` 5000): my prototype's accept test failed on exactly this and was kept in the patch as evidence. So the ATLOWLVL "saveable on request" offer at 586 and 715 C ends in a refusal when the user presses Accept, and a one-term curve below 800 C would change nothing a user can reach. That is a finding for the owner (ROADMAP ATLOWLVL row updated): either low-level results are meant to be storable (raise both bounds together, then the prototype `midcurve_proto.patch.txt` applies: it acts only for two or more tuned zones under 800 C when the refit is refused, one-zone kilns and every level from 800 C up are bit-identical, no flag moves, e3q `PASS 4443/4443` with it) or they are not (then the offer should say so).

## 1. Trace (autotune seeds 0 to 2, nominal bracket; `trace_q1.txt`, `mc_trace.json`)

u_cp = the engine's checkpoint hold duty at T_cp, u_inf = its dwell hold duty at T_test, true = the plant's steady duty with all three readings at that temperature (`steady.c`: Newton on the plant's own steady state). Duties bottom / middle / top; seed 0 shown, seeds 1 and 2 within 0.03 of it (all 15 rows in `trace_q1.txt`).

| level (T_cp / T_test, C) | engine u_cp | true at T_cp | engine u_inf | true at T_test | middle ratio engine / true / bounds (radiative..linear) |
|---|---|---|---|---|---|
| 586 (445 / 586) | 0.445 / **0.110** / 0.278 | 0.464 / **0.014** / 0.272 | 0.625 / 0.068 / 0.408 | 0.600 / 0.061 / 0.393 | 1.62 / 0.23 / 0.48..0.75 |
| 715 (542 / 715) | 0.530 / **0.153** / 0.345 | 0.556 / **0.046** / 0.352 | 0.707 / 0.112 / 0.535 | 0.672 / 0.107 / 0.516 | 1.36 / 0.43 / 0.46..0.75 |
| default (717 / 948) | 0.638 / **0.227** / 0.504 | 0.674 / **0.108** / 0.519 | 0.866 / 0.250 / 0.870 | 0.842 / 0.215 / 0.849 | 0.91 / 0.50 / 0.43..0.75 |
| cone 5 (895 / 961) | 0.775 / **0.311** / 0.746 | 0.797 / **0.187** / 0.758 | 0.881 / 0.252 / 0.892 | 0.852 / 0.221 / 0.872 | 1.23 / 0.85 / 0.80..0.93 |
| 1000 stated (756 / 883 to 1000, the detector lowers it) | 0.651..0.669 / **0.239..0.249** / 0.540..0.556 | 0.697 / **0.123** / 0.563 | 0.809..0.901 / 0.216..0.282 / 0.762..0.948 | 0.787..0.889 / 0.181..0.244 / 0.739..0.947 | 0.86..1.13 / 0.51..0.68 / 0.42..0.85 |

Temperatures at the checkpoint and the dwell: every zone reads within 0.5 C of T_cp and T_test (`mc_lines.txt`: `rd`). The hold is unsettled: the middle's duty at the checkpoint is 2 to 8 times its settled value and still falling at the end of the 1 h hold (flag `cp_unconverged` at the low levels). The ends settle (bottom 0.445 against 0.464) because their loss is large and fast; the middle's duty is mostly heat the walls and the neighbours have not finished storing. At 586 and 715 C the true ratio lies below the radiative bound, so even a settled value would be refused: the coupling is the second cause there.

## 2. Candidate curves against the plant's true loss (`cand_q2.txt`, `steady_true.txt`)

True steady heat of the plant with all three zones at one temperature (nominal bracket; low and high brackets within 1 percent up to 1000 C): total heater power 3743 / 4579 / 6680 / 7258 / 9824 W at 586 / 715 / 950 / 1000 / 1186 C; middle duty 0.0605 / 0.1074 / 0.2157 / 0.2444 / 0.3705 (the bottom and top zones need duty over 1.0 at 1186 C: the plant cannot hold it, the point is on the loss curve not a reachable hold). Candidates (all anchored on the middle's dwell duty): constant K (today), C1 = shape of the curve through the sum of the three duties (two points, a negative term dropped), C2 = that sum minus the end zones' curves (identical to today in every row), C3 = mean shape of the end zones' curves, C4 = radiative, C5 = the middle's own two-point refit with the TRUE checkpoint duty (oracle: it comes out radiative, alpha negative). Relative error of the middle duty, mean over the runs:

| group (runs) | candidate | 586 C | 715 C | 950 C | 1000 C | 1186 C |
|---|---|---|---|---|---|---|
| low test level (6) | today (constant K) | +35% | -7% | -38% | -42% | -55% |
| | C1 total shape | +35% | -7% | -37% | -42% | -54% |
| | C3 end zones' shape | +30% | -3% | -25% | -27% | -34% |
| | **C4 radiative** | +12% | +11% | +30% | +35% | +54% |
| hot test level (9) | today | +146% | +71% | +14% | +6% | -17% |
| | C1 | +119% | +57% | +14% | +8% | -7% |
| | C3 | +87% | +41% | +14% | +11% | +4% |
| | C4 | -1% | -2% | +15% | +19% | +36% |

(Errors below the test level matter too: a firing climbs through them, and today's constant K asks 2.5 times the middle's true duty at 586 C when anchored at 948 C.) The measured coupling, `steady_true.txt`: the middle reading depends equally on the bottom duty and its own at every level (586 C: 482 / 482 / 383 C per unit duty for bottom / middle / top; 950 C: 355 / 352 / 286), so the neighbours' heat is as large as the zone's own and its share moves with the loss: that is why one shape cannot serve it. Nothing the engine measures before the dwell (the sum, the end zones' curves, their duties) says how fast the middle's share grows; only the radiative curve, which is a prior, happens to land on it.

## 3. Firings (`ownerkiln3/fire_ok3.jsonl`, `fire_c7.jsonl`, `fire_table_*.txt`)

Gains of each autotune row (RXZ lines of the row; only the middle zone's `lsrc alpha beta tamb tlo thi` replaced by the candidate, K, tau, L, Kp, Ti unchanged), the real executor on ownerkiln3 (`sim_realexec`, nominal supply, start 20 C), cones 04, 6 and 10. Cone error bottom / middle / top (negative = short), range over the rows of a level; "fin" = runs the executor ended itself (a plateau end counts), "trip" = runs with a guard trip.

| level | cone | today: fin / trip, error, hours | C4 radiative | C1 total shape | C3 end zones' shape |
|---|---|---|---|---|---|
| 586 (3) | 04 | 3 / 0, +0.05..+0.10 / -0.04..-0.01 / -0.09..-0.03, 14.8..16.5 | 3 / 0, +0.06..+0.08 / +0.09..+0.12 / -0.11..-0.08, 11.5..12.0 | as today | 3 / 0, -0.15..+0.04 / -0.22..-0.05 / -0.29..-0.09 |
| 586 (3) | 6 | **0 / 3**, -4.6..-3.4 / -4.4..-3.1 / -5.0..-3.8, 20.9..22.1 | **3 / 0**, -0.21..-0.17 / +0.12..+0.15 / -0.78..-0.71, 19.6..23.7 | 0 / 3 | 0 / 3 |
| 715 (3) | 04 | 3 / 0, -0.11..+0.03 / -0.18..-0.07 / -0.25..-0.11, 13.1..14.4 | 3 / 0, +0.05..+0.10 / +0.05..+0.13 / -0.10..-0.06, 11.7..12.0 | as today | 3 / 0, -0.16..-0.08 / -0.21..-0.13 / -0.30..-0.22 |
| 715 (3) | 6 | **0 / 3**, -3.8..-3.3 / -3.6..-3.0 / -4.2..-3.8, 18.9..19.8 | **3 / 0**, -5.7..-0.2 / -5.6..+0.2 / -6.1..-0.8, 13.4..21.7 (2 of 3 reach) | 0 / 3 | 1 / 2 |
| default (2) | 04 | 2 / 0, +0.02..+0.08 / +0.03..+0.08 / -0.13..-0.08 | +0.05 / +0.11 / -0.11 | within 0.05 | within 0.05 |
| default (2) | 6 | 2 / 0, -5.9..-0.24 / -5.8..+0.15 / -6.4..-0.81 (1 of 2 stops at 1092 C) | -0.26 / +0.18 / -0.84, 18.4..18.5 (2 of 2 reach) | 2 of 2 reach | 2 of 2 reach |
| cone 5 (3) | 6 | 3 / 0, -5.9..-0.24 (1 of 3 stops at 1092 C) | 3 of 3 reach, -0.26..-0.24 / +0.15..+0.18 / -0.84..-0.81 | 3 of 3 reach | 3 of 3 reach |
| 1000 (3) | 6 | 3 / 0, -6.1..-0.25 (1 of 3 stops) | 3 of 3 reach, 18.2..19.0 h | 1 of 3 stops | 2 of 3 reach |
| hot levels (8) | 6 | 4 of 8 reach | 8 of 8 | 6 of 8 | 7 of 8 |
| hot levels (8) | 10 | 8 / 0; reaches (-0.4) in 3 of 8, 22.9..39.4 h, the rest finish short (-6.2..-7.6) | 8 / 0; reaches in 0 of 8, finishes short (-6.9..-8.4), 18.8..24.6 h | 8 / 0; reaches in 2 of 8 | 8 / 0; reaches in 1 of 8 |
| 586 and 715 (6) | 10 | 1 finishes, **5 trip**, 28.9..43.3 h | 6 / 0; 3 reach, 23.9..40.7 h | 1 finishes, 5 trip | 2 finish, 4 trip |

C4 at cone 04 costs +0.03 cone of middle error at the default level against today's worst (+0.11 against +0.08), well inside the 0.35 window; the C7 row (half the dwell duty linear, half radiative, `fire_table_c7.txt`) is the cautious middle: 586 C cone 6 finishes with no trip at -2.1..-0.7 (25 to 32 h) and cone 04 has a wider spread (-0.28..+0.14). Only variation 0 (nominal supply, start 20 C) was fired, not the start 18 / 28 C and supply-walk variations: an open limit. Guard trips in all 168 + 42 firings above: only the today and C1/C3 rows at 586 / 715 C (guard 4, drift) trip.

## 4. Decision

The criterion (better or equal everywhere, clearly better at low test levels) is met by the radiative curve restricted to test levels under 800 C (equal by construction at every other level; at the default levels it would cost the cone 10 reach row, which is why the prototype stops at 800 C), but the benefit cannot reach a user because the K the same result carries is over the store bound (section answer 4). Building a curve whose result Accept refuses would be dead code. **Not built.** The prototype (flag `AUTOTUNE_AZ_RF_ONE_TERM`, `aaz_loss_radiative_through`, the result and accept edits, dashboard flag name, unit tests; test-only knobs `KILN_MIDCURVE` in `sim_tube_study.c` and `sim_autotune_e3q.c`) is kept as `midcurve_proto.patch.txt`; its unit tests pass (ident, result build) except the accept test, which fails on the K bound, as it should until the bound is raised. The sim tests run with the prototype applied: `autotune_engine_prestart`, `main` (40671 / 40671 and 3 other sub-suites), `sim_at_e3q` PASS 4443 / 4443 (same as before), `sim_autotune_ab` 89 / 89. Not run: a target build, negtest (nothing landed).

## Method and limits

- Candidates were applied by replacing the middle zone's loss-curve fields in the RXZ gains lines (the harness's `zone_model_at` stub builds a `zone_cfg_t` and calls the production inline, so the executor sees the curve as stored by Accept, but WITHOUT the store's validity check, which would have refused it); the prototype's engine path was verified by unit tests, not by firings.
- `steady.c` is test code that includes `sim_plant.c`; `build_steady.ps1` builds it against a host-test output directory (needs `host_tests_common_flags.rsp`). The true duty above 1000 C needs a duty scale (`PSCALE=2`: duty printed x scale).
- One autotune per (level, seed): 15 rows on ownerkiln3 (3 seeds of 586, 715, default, cone 5 and 1000 stated; the 1000 level is lowered to 883 / 905 / 1000 C by the detector). One default row was refused (seed 1, 16 h limit): 14 firing rows.
- ownerkiln2 (variant 4): `ownerkiln2/at_rows*.jsonl`, 15 of 15 refused, so no firing. The size presets were checked with `sim_at_e3q` (`MCZ` lines, 15 runs of the two presets): every zone two-point.
- Scripts: `at3_run.py` (copy of the AT_OWNERKILN3 runner), `mc_trace.py`, `mc_cand.py`, `mclib.py`, `mc_fire.py`, `mc_fire_table.py`. Plant cold response and creep caveats of `AT_OWNERKILN3_STUDY.md` apply.

## 5. MIDCURVE-3 (2026-12-27, base origin/dev `c09b941f0`; host simulation only)

**What was decided.** A first version of this package (K bound 20000, tau bound 172800 s, configuration version 31 for such values, a one-term radiative loss curve below 800 C) was built, tested and reviewed, and then taken out. The review found four problems: the version 30/31 pair made every switch to, and restore of, a saved kiln configuration holding a wide value roll back or be refused as corrupted (the swap's byte compare and the package hash saw different version bytes); the one-term curve hid a welded middle relay (found in 0 of 12 runs, 12 of 12 without the curve), because feedforward at 0.25 to 0.6 duty leaves no sustained off stretch for guard 3 (`thermal_guard.c`, about 120 s of commanded off); K over 5000 became saveable from 800 C up with no curve, flag or note (804 C seed 1, cone 6: +0.93 / +1.30 / +0.35 cone, 27.2 h, no trip); and older firmware does not leave a version 31 file alone. The curve is kept as a patch (`docs/sim/data/midcurve/midcurve_proto.patch.txt`, with the one-term code and the study dumps) and the weld result is the reason it is not built.

**Built instead (small).** The store bounds stay as they are (`ZONE_MODEL_K_MAX` 5000, `ZONE_MODEL_TIME_MAX_S` 86400 s, configuration version 30, same layout). When Accept finds a measured model outside them it stores it scaled: `s = min(1, 5000 / K, 86400 / tau)` (`autotune_az_store_scale_inl`), stored K = s x K, stored tau = s x tau; dead time, Kp, Ti and Td are unchanged, so the early slope K / tau (what the controller's first response sees) is the measured one and K is nearer the true value at a higher temperature (the middle zone's K is 8285 at 586 C against 3700 at 948 C). It applies at every test level, also from 800 C up. A result inside the bounds has `s == 1.0` exactly and is stored bit-identically (unit test). The adaptive baseline K is the scaled K; a scaled zone stores no loss curve (a two-point curve belongs to the unscaled K) and its coupling row, column and diagonal are cleared as for every tuned zone, so nothing derived from the old K survives. Only a K over 20000 or a tau over 172800 s (`ZONE_AUTOTUNE_RESULT_K_MAX`, `ZONE_AUTOTUNE_RESULT_TAU_MAX_S`) is still refused as garbage, as is a dead time over 86400 s or a controller gain over its bound. Offer and Accept use the same function (`autotune_az_bounds_inl`, `autotune_az_result_ok.h`): the status field `az_store_refusal` names a refused zone in plain words and replaces the save button on both pages; a result that is only scaled is offered, with a note on both pages that the zone's values were limited and that a much hotter firing needs an autotune at a higher cone. The single-zone step and relay fits keep their own 5000 bound.

**Measured (ownerkiln3, variant 5, nominal bracket and supply; origin/dev executor; autotune results of 586, 715, 800 and 804 C, seeds 0 to 2; all 12 middle zones are over the K bound (5055 to 8285), two of them (586 C seeds 0 and 1) also over the tau bound; arm a = unscaled K and tau as measured, arm b = the pair Accept now stores; `mc3_fire.py`, `mc3_summary.py`, data `docs/sim/data/midcurve/mc3_*`).** Arm a is not a thing the firmware can store (dev refuses all 12 rows); it is the reference.

| level | cone | arm a: finished / trips / cone error range | arm b: finished / trips / cone error range |
|---|---|---|---|
| 586 | 04 | 3 / 0 / -0.09..+0.10, 14.8..16.5 h | 3 / 0 / -0.23..0.00, 13.3..13.8 h |
| 586 | 6 | 0 of 3 (3 trips at 20.9..22.1 h, guard 4) | 0 of 3 (3 trips at 17.4..23.1 h) |
| 586 | 10 | 0 of 3 (3 trips) | 0 of 3 (3 trips) |
| 715 | 04 | 3 / 0 / -0.25..+0.03 | 3 / 0 / -0.31..-0.10 |
| 715 | 6 | 0 of 3 (3 trips) | 2 of 3 finish (-0.76/-0.46/-1.29, and -4.1..-4.6 short), 1 trip |
| 715 | 10 | 1 of 3 finishes short (-3.1..-4.5), 2 trips | same |
| 800 | 04 / 6 / 10 | 3 / 0 each; cone 6 -1.60..-0.30; cone 10 -3.57..-1.89 | 3 / 0 each; cone 6 -1.43..+0.06; cone 10 -3.45..-1.79 |
| 804 | 04 / 6 / 10 | 3 / 0 each; **cone 6 up to +1.30** | 3 / 0 each; cone 6 -0.78..+0.19; cone 10 -3.13..-1.17 |

- Over-fire: arm a has one row over +0.35, 804 C seed 1 at cone 6 (+0.93 / +1.30 / +0.35 cone, 27.2 h, no trip), the row the review found; arm b stores the scaled pair and fires the same row at -0.13 / +0.19 / -0.68 (24.9 h). No arm b row is over +0.35 (10 minute hold; see the late welds and long holds below).
- The 586 and 715 C results at cone 6 and 10 still end on guard 4 or short, in both arms: the scaled K does not give those levels a curve, and that is what the existing low-level note (saveable on request only, "a hotter firing may need an autotune at a higher level") says. Scaling neither fixes nor worsens it; at 715 C cone 6 it helps (3 trips become 1).
- Cone 04 (the level these results are closest to): every row finishes with no trip in both arms, inside -0.31..+0.10 cone, about 1 to 3 h faster in arm b at 586 C.
- Results inside the bounds are not run twice: arm b is the same gains file (bit-identical by construction and by `test_autotune_az_accept`: factor exactly 1.0, K, tau and loss curve unchanged). `size_6h_3z` (5 e3q runs at the default level): no result is refused by the store bounds ("0 unacceptable fired"), so none is scaled and the preset is unchanged; `sim_autotune_e3q` PASS 4443/4443, `sim_autotune_ab` 89/89, `sim_realexec` self-check passed. The 586, 715 and 800 C levels were not run on the size presets.

**Faults with scaled results (586 and 715 C seed 0 results, cones 04 and 6, arm a against arm b).**

| fault | arm a found / 12 | arm b found / 12 | notes |
|---|---|---|---|
| middle relay welded at true 500, 700, 900 C | 12 of 12 (7.3..9.1 h) | **10 of 12 (8.0..8.6 h)** | both misses are the weld at 900 C, cone 6 (586 and 715 C seed 0): the firing runs on and finishes -0.40 / +0.14 / -0.97 cone, 12.1 and 12.3 h, no trip |
| dead element, bottom and middle (700 C) | all trip (4.7..19.2 h) | all trip (4.8..15.7 h) | as today |
| sliding thermocouple 0.6 C/min from 700 C, bottom and middle | all trip (5.7..8.4 h) | all trip (5.9..8.3 h) | as today |

The requirement that a welded middle relay is found in 12 of 12 is met at 500 and 700 C (8 of 8) and not at 900 C cone 6 (0 of 2; the cone 04 weld at 900 C trips). It is not a new class: the review measured 8 of 12 for the dev results of the default and cone 5 levels with the misses at 900 C only, and the guard-3 rule (current seen in windows commanded off, accumulated instead of sustained) is the repair it named. Scaling lowers the stored K, so feedforward asks for more duty and the off stretches the guard needs get shorter.

**Late welds and long holds (review, 1584 firings on ownerkiln3, a middle relay that welds; 6 ordinary and 12 scaled results).** The tables above use a 10 minute hold and welds up to 900 C; later welds and holds of 0, 30 and 60 minutes show more:

| cone, weld at | ordinary results (missed / a zone over +0.35 / worst) | scaled results |
|---|---|---|
| 04, 800 to 1000 C | 24 of 70 / 5 / +0.51 | 13 of 140 / 10 / +0.54 |
| 6, 800 to 1000 C | 78 of 78 / 2 / +1.05 | 137 of 156 / 2 / +0.96 |
| 6, 1050 to 1170 C | 78 of 78 / 0 / +0.28 | 145 of 156 / 26 / +1.16 |

**Ruling (2026-12-27):** scaled results are accepted. Detection is not worse than with ordinary results, but a missed weld can over-fire the middle zone by about one cone (17 percent of the late cone 6 welds with scaled results, none of 78 with ordinary ones). The same results stored unscaled do it too. Cause in the traced rows: the hold-back for a weak zone reaches its cap (about 9.4 h) before the rule that ends the firing at +0.30 cone acts. The same cap over-fires healthy cone 6 firings with 30 and 60 minute holds (scaled 4 of 60, worst +0.61; ordinary 2 of 30, worst +0.50): ROADMAP row HOLDCAP.

**Tests.** `test_autotune_az_accept.c`: six real-shaped pairs (K above 5000, tau above 86400, both, the 586 C seed 0 middle zone, the garbage ceilings themselves) store as `s x` K and tau, K / tau kept, dead time, Kp, Ti, Td and the end zone untouched, baseline K scaled, no loss curve, coupling cleared, stored pair inside the bounds; factor exactly 1 inside; K 25000 and tau 200000 s refused with the value named. `test_zones_http.c` `test_midcurve_586_all_seeds_end_to_end`: the three real 586 C results (seeds 0, 1, 2) are storable by the offer predicate, committed by the real `autotune_az_accept_commit` into the real store, equal to the cfg file, reloaded after RAM is wiped, served by `GET /api/zones`, exported as a blob (version 30), normalized and compared the way the kiln configuration switch compares (`zones_config_blob_normalize_for_compare` against a read-back after import), restored, and persisted. `test_dashboard_autotune_http_get_handlers.c`: the status field is empty inside the bounds, names the zone and quantity for a garbage tau or K and turns the save-on-request offer off, and offers K 8285 / tau 100000 s. `test_autotune_all_zones_ui.js`: both pages show the refusal instead of the save button and the limited note for a result above the saved bounds.


**C. Same curve at 800 C and above (measured, NOT built).** ownerkiln3, 8 saveable hot rows (default 2, cone 5 3, 1000 stated 3), cones 6 and 10, element power 100 / 95 / 90 percent (`RX_PWR_X`), nominal start; the middle zone's curve replaced as in section 3 (today = K only, C4 = radiative); the executor is origin/dev (gains-file columns are identical there) or the LEADBACK diff (`2e5c56d58..ccdc57be8`, applied to this tree without conflicts). "reach" = finished with all zones inside -1.0..+0.35 cone (cone 10: bottom above -0.6, middle above -1.5). Data `mc2_fire_*.jsonl`, `mc2_summary.py`.

| executor | cone | power | today: reach / hours | C4: reach / hours |
|---|---|---|---|---|
| dev | 6 | 100 | 4 of 8 / 19.9..20.6 (other 4 end at plateau 12.3..12.7) | 8 of 8 / 18.2..20.5 |
| dev | 6 | 95 | 2 of 8 | 1 of 8 |
| dev | 6 | 90 | 0 | 0 |
| dev | 10 | 100 | 3 of 8 / 37.8..39.4 | 0 of 8 / 18.8..24.6 (finish short) |
| LEADBACK | 6 | 100 | 8 of 8 / 19.4..20.8 | 8 of 8 / 18.2..20.5 |
| LEADBACK | 6 | 95 | 8 of 8 / 20.4..24.1 | 7 of 8 |
| LEADBACK | 6 | 90 | 0 | 0 |
| LEADBACK | 10 | 100 | 8 of 8 / 36.5..39.4 | 8 of 8 / 32.7..37.3 |
| LEADBACK | 10 | 95 and 90 | 0 | 0 |

No row went over +0.35 on either column. **Why 20 h against 12 h:** it is not slower. The rows that reach take the same 19.4..20.8 h today and 18.2..20.5 h with the curve; the 12 h figure is the average of the 4 rows that end early at the plateau (1092 C, "finished short"). The curve only turns those 4 rows into rows that run on to 1186 C. LEADBACK removes the early plateau end itself, which is why today's column then also reaches in 8 of 8; the curve then buys about 3 h at cone 10 and loses one row at 95 percent power. size_6h_3z: the e3q runs give all three zones a two-point curve at T_test 1105 C (`MCZ` lines), so a refused-refit rule does not act: identical by construction (only seed 2 printed by the harness, 3 seeds run, no supply variation run for the preset).
**Recommendation: do not ship C.** Without LEADBACK it trades cone 10 (3 of 8 to 0 of 8) and 95 percent power (2 to 1) for cone 6 at nominal supply; with LEADBACK it gains nothing. Needs the owner's ruling.

**Not checked:** kiln behaviour; seeds, supply and start variations beyond nominal; ownerkiln2 and the low and high brackets; faults in the top zone; a one-zone kiln (its stored values are bounded as before by the same code, nothing else changed); the effect of the scaled K on the profile feasibility pages (they read the stored K and tau); a run of the full `-Fast` suite (the coordinator batch-runs it).
