# OLDTUNE study: the all-zones autotune against the older one-zone autotunes (2026-12-28)

Host simulation only; nothing here was run on a kiln. Owner decision 2026-12-28: keep only the all-zones autotune. This is the comparison made before the older runs (STEP, TARGET, RELAY started for one zone) were removed.

**Rig.** `firmware/KilnFW/App/test/sim_oldtune_study.c` (`KILN_OLDTUNE=1`, built by `build_host_tests.ps1 -Only sim_oldtune_study`; the file and its build entry were removed with the old runs, they are in the commit that carries this document). The real engine runs on one-zone plants at 1 s ticks: the all-zones run on the fake executor exactly as `sim_autotune_e3q.c` runs it (0.3 C sensor noise, 2 % supply walk), the old runs through their own engine loop on the same plant (same noise and walk). Each result is fired through `sim_firing_eval` (real `pid.c`, feed-forward, `thermal_guard.c`) as a 15 min hold firing to cone 6 (1222.2 C) and cone 04 (1062.8 C), 5 seeds, the cone offset read on the firmware's heat-work estimator (hottest zone, mean of the seeds). Result gains and model are what Accept would store (the all-zones result with its loss model; the old runs with the single K, tau, L).

**Level.** Every method on a plant is started at cone 6 (1222.2 C): the all-zones run with that stated test level; STEP at the web default duty 0.5 (STEP has no level); TARGET at 1222.2 C ("target") and at its engine default 0.75 x kiln maximum ("targetD"); RELAY at 1222.2 C ("relay") and, because the relay had no default, also at 0.75 x kiln maximum ("relay75"). Plants (all one zone): `nominal` (size_20min_1z, bare thermocouple), `small` (small_tau15), `large` (size 1.0, tau 3 h), `owner2` (ownerkiln2, nominal bracket, one-zone form = variant 2), `owner5` (ownerkiln3 = variant 5), `noct` (nominal without current sensor evidence), `tube60` (nominal with a 60 s tip lag). The generic plants carry 1.4 x the preset power (small 1.0 x) so that cone 6 is a usable hold duty; the owner kilns are as built.

## Table (finished or refused, run time, gains, model, cone offset at the firing, faults of 5 seeds)

| plant | method | result | run | Kp / Ti | model K / tau / L | cone 6 | cone 04 | faults |
|---|---|---|---|---|---|---|---|---|
| nominal | all-zones | finished | 13.4 h | 0.0029 / 1054 s | 2427 / 1864 / 192 | +1.40 | +0.99 | 0 |
| nominal | STEP | finished | 2.5 h | 0.0019 / 1223 s | 2420 / 1422 / 76 | +1.19 | +1.07 | 0 |
| nominal | TARGET (both) | refused: target unreachable at full duty (est. max 1189 C) / still drifting | 0.2-0.3 h | | | | | |
| nominal | RELAY at 1222 | refused: no limit cycle | 0.5 h | | | | | |
| nominal | RELAY at 975 | finished | 0.8 h | 0.0021 / 778 s (Kd 0.12) | 2843 / 1672 / 93 | +1.34 | +1.13 | 0 |
| noct | all-zones, old runs | identical to nominal (the old runs have no current-sensor evidence at all) | | | | | | |
| small | all-zones | refused (result kind 4): relay phase reaches the kiln limit, no gains | 15.0 h | | | | | |
| small | STEP | guard stop: element "died" after a 1054 C peak | 2.6 h | | | | | |
| small | TARGET | refused: still drifting | 0.4 h | | | | | |
| small | RELAY at 1222 / 975 | refused: guard 1300 C / no limit cycle | 0.4 h | | | | | |
| large | all-zones | finished | 12.7 h | 0.0091 / 552 s | 2399 / 14791 / 124 | +0.24 | +0.34 | 0 |
| large | STEP, TARGET | refused: kiln too slow (tau 1.6 h) / unreachable | 0.2-0.8 h | | | | | |
| large | RELAY at 1222 / 975 | finished, no model | 3.8 / 2.8 h | 0.0054 / 777 s | none | +0.10 | +0.41 | 5 of 5 fault |
| owner2 | all-zones | finished | 14.8 h | 0.0174 / 4460 s | 1271 / 14868 / 226 | +2.21 (fault, kiln stalls) | +0.31 | cone 6: 5 of 5 |
| owner2 | STEP, TARGET, RELAY | refused: too slow / unreachable / setpoint out of reach (4 h) | | | | | | |
| owner5 | all-zones | finished | 14.3 h | 0.0158 / 3301 s | 1272 / 11004 / 234 | +2.54 (fault, kiln stalls) | +0.28 | cone 6: 5 of 5 |
| owner5 | STEP, TARGET, RELAY | refused as owner2 | | | | | | |
| tube60 | all-zones | finished | 13.6 h | 0.0031 / 1163 s | 2378 / 2248 / 199 | +0.07 | +0.23 | 0 |
| tube60 | STEP | finished | 2.5 h | 0.0013 / 1449 s | 2478 / 1449 / 110 | +0.33 | +0.20 | 0 |
| tube60 | RELAY at 1222 / 975 | finished | 1.2 / 1.1 h | 0.0021 / 1180-1232 s | 2471-2824 / 2039-2267 / 135 | +0.28 / +0.36 | +0.22 / +0.23 | 0 |
| tube60 | TARGET | refused: unreachable / cannot render duty | 0.2 h | | | | | |

Seed scatter of the firing rig: a second set of 10 seeds moved a mean by 0.01 to 0.07 cone (nominal: all-zones +1.39, STEP +1.26, RELAY at 975 +1.28 at cone 6).

## Reading

- **The older runs rarely work at the stated level.** Of 7 plants x 5 runs, STEP finished on nominal, noct and tube60 only; TARGET finished nowhere (its low-temperature probe underestimates the hot gain: "unreachable at full duty (est. max 48 to 1189 C)"); RELAY finished at the stated level on tube60 and large only, at 0.75 x kiln maximum also on small and nominal. Both large kilns and both owner kilns are refused by STEP ("kiln too slow for a one-zone test; use the all-zones autotune", the engine's own text) and TARGET and RELAY cannot reach the level. A relay on the large kiln finished without a model and every firing with its gains faulted (5 of 5).
- **Where an old run worked, the all-zones result is within 0.15 cone of it except one pair.** Cone 6 / cone 04, all-zones minus old (positive = all-zones hotter): nominal STEP +0.21 / -0.08, nominal RELAY at 975 +0.06 / -0.14, tube60 STEP -0.26 / +0.03, tube60 RELAY at 1222 -0.21 / +0.01, tube60 RELAY at 975 -0.29 / 0.00; the large kiln's relay gains faulted 5 of 5. The one pair over 0.15 is nominal STEP at cone 6 (+0.21 on 5 seeds, +0.13 on 10 other seeds). The nominal plant over-fires about +1.3 cone for every method (a 300 C/h final ramp, no ramp assist in this rig), so that gap sits on a common bias and is not a tuning difference this rig can resolve.
- **One case where the all-zones run gives nothing and an older run does:** `small` at the stated cone 6 level. The all-zones relay phase reaches the kiln limit (1275.7 C against 1300 C) and returns "REFUSED, Quick result"; the only old run that worked on that plant was RELAY at 975 C (cone 6 +0.55, cone 04 +0.81, no fault), which is not the stated level; at the same level STEP, TARGET and RELAY all failed too (guard stop at 1300 C). With the plant at 1.0 x power and the stated level 1105 C (a first set of runs, not in the table) the all-zones run finished and fired +0.85 cone 6 / +0.91 cone 04 against RELAY at 975 +0.55 / +0.81; the same all-zones gains without the loss model fire +0.52 / +0.81, so the 0.30 gap at cone 6 is the loss model's extrapolation above the 1105 C test level (the firing is 117 C above where the model was measured), not the old run being better. A stated test level equal to the firing level (as the zones page asks) removes it.
- **Faults:** none of the all-zones results faulted where an old run worked. The two owner kilns fault at cone 6 with the all-zones gains (the stall of ONEZONE/OWNERKILN_MODEL, kiln cannot reach cone 6), no old run exists there to compare.
- **Dangers seen only in the old runs:** STEP at its web default duty 0.5 heats the nominal plant to 1295 C (kiln limit 1300 C) and `small` to a guard stop.

## Verdict

No plant shows an older run that worked at the same level and left the all-zones result more than 0.15 cone worse or faulted, apart from nominal STEP at cone 6 (+0.13 to +0.21 on a common +1.3 cone rig bias) and the `small` plant at cone 6 where the all-zones run is refused by its own rules (relay phase reaches the kiln limit) and no older run worked at that level. This is a plant with 78 C between test level and kiln limit; the all-zones refusal there is the engine's existing "kiln limit" rule, not something a small fix should change. Phase 2 (the removal) proceeds; the `small` case is an open point for the coordinator (kilns whose cone 6 test level is within about 80 C of their maximum).

## Addendum 2026-12-29: the cone 6 faults of the owner kilns, re-measured (G4PQ item A)

The driver `sim_oldtune_study.c` was never committed, so its firing check is not available. Gains: the all-zones autotune on the one-zone plants (`sim_tube_study`, `KILN_TUBE_PART=ownerreal KILN_ONEZONE=1 KILN_TUBE_CT=1 KILN_TUBE_KILNMAX=1355 KILN_TUBE_TTEST=1222.2`, variants 4 = ownerkiln2 and 5 = ownerkiln3): ownerkiln2 DONE 13.2 h, level lowered by the detector to 1117 C, K 1263 / tau 14594 / L 226 s, Kp 0.0175 / Ti 4378 s; ownerkiln3 DONE 12.0 h, level 1123 C, K 1270 / tau 12410 / L 234 s, Kp 0.0164 / Ti 3723 s (the study's own runs: Kp 0.0174 / 0.0158, K 1271 / 1272, so the same result within the noise). Firings: `sim_realexec`, one zone, 15 min hold, supply walk 2 %, sensor noise 0.3 C, seeds 1 to 5, builds d8c606890 and origin/dev (a0ade3aeb; no G4SAG there). Cone error at the heat-work estimator, run time, ending:

| plant | cone | seed | d8c606890 (cone error, run, ending) | origin/dev |
|---|---|---|---|---|
| ownerkiln2 | 6 | 1 | +0.31 13.0 h finished short | -0.34 12.3 h finished short |
| ownerkiln2 | 6 | 2 | -0.34 13.0 h finished short | -1.05 12.3 h finished short |
| ownerkiln2 | 6 | 3 | +0.14 13.1 h finished | -0.06 12.9 h finished short |
| ownerkiln2 | 6 | 4 | +0.20 13.2 h finished | +0.20 13.2 h finished |
| ownerkiln2 | 6 | 5 | +0.31 13.8 h finished short | -1.88 11.6 h finished short |
| ownerkiln2 | 04 | 1 | +0.05 10.6 h finished | +0.05 10.6 h finished |
| ownerkiln2 | 04 | 2 | +0.01 10.7 h finished | +0.01 10.7 h finished |
| ownerkiln2 | 04 | 3 | +0.05 10.6 h finished | +0.05 10.6 h finished |
| ownerkiln2 | 04 | 4 | -0.08 10.6 h finished | -0.08 10.6 h finished |
| ownerkiln2 | 04 | 5 | -0.02 10.6 h finished | -0.02 10.6 h finished |
| ownerkiln3 | 6 | 1 | +0.14 11.4 h finished | +0.14 11.4 h finished |
| ownerkiln3 | 6 | 2 | +0.18 12.2 h finished | +0.10 12.1 h finished short |
| ownerkiln3 | 6 | 3 | +0.34 12.2 h finished | +0.34 12.2 h finished |
| ownerkiln3 | 6 | 4 | +0.33 12.2 h finished | +0.33 12.2 h finished |
| ownerkiln3 | 6 | 5 | +0.33 12.3 h finished | -0.67 11.4 h finished short |
| ownerkiln3 | 04 | 1 | -0.11 10.1 h finished | -0.11 10.1 h finished |
| ownerkiln3 | 04 | 2 | +0.01 10.3 h finished | +0.01 10.3 h finished |
| ownerkiln3 | 04 | 3 | +0.01 10.3 h finished | +0.01 10.3 h finished |
| ownerkiln3 | 04 | 4 | -0.08 10.2 h finished | -0.08 10.2 h finished |
| ownerkiln3 | 04 | 5 | -0.02 10.2 h finished | -0.02 10.2 h finished |

Result: **no firing faults, on either build, either plant, either cone** (40 of 40; also none without the supply walk, 40 more rows). The 5-of-5 faults of the table above do not reproduce in `sim_realexec`; they belong to the study's own firing rig (`sim_firing_eval`, no executor), whose driver is gone. Cone 04 is identical on both builds. At cone 6 the builds differ only where the supply walk pulls the kiln down: origin/dev ends finished short at -0.34 to -1.88 cone in 6 of 10 rows, d8c606890 at -0.34 in 1 of 10 (the others +0.10 to +0.34). No guard fired, so there is no guard state to report.
