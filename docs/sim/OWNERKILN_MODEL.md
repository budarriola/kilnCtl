# ownerkiln: the owner's real kiln as a named sim plant (2026-12-24 run, round 6a)

Host simulation only. No board or kiln was touched. Every input is the logged run `logs/kiln_runs/autotune_2026-12-24/` (read-only, copied once per fit).
Plant name: `ownerkiln` (nominal bracket), `ownerkiln_low`, `ownerkiln_nom`, `ownerkiln_high`, `ownerkiln_asrun` (`sim_kiln_preset_by_name`); in the harnesses it is variant 3
(`RX_VARIANT=3`, `KILN_OWNERREAL_VARIANTS=3`). Zone order in the sim: 0 bottom, 1 middle (J7), 2 top (log z2 / z1 / z0).

**Read this first.** The run was stopped by order at about 600 C (the hottest reading in the log is 598.0 C) and then cooled for 6 h 07 min. **Everything above about 600 C is extrapolation**, and the run cannot decide how fast the
real kiln loses heat above that. So the plant comes in four brackets. Rows run on the brackets are predictions with a range, not a measurement.
Every statement here is a sim prediction, not verified on the kiln.

## History (rounds 1 to 3, one paragraph)
Round 1 fitted one lumped node per zone, round 2 added a wall slab and a moisture sink, round 3 fitted the raw thermocouple channels and the heat the elements actually
delivered (rebuilt from the relay states) and added water and a lid bracket. Round 3 missed its accuracy targets (13 of 25 values on a bound, full-power steady 1530 to
1710 C). Round 4 replaced it: fewer fitted values, a reviewed structure, a fixed absolute gate; rounds 5, 5b and 6a refit it and corrected the rows. The round 3 water, lid bracket and multipliers are removed.

## What the model is
Per zone: a hot-face node H (the heating elements and the inner brick face), an internal-mass node M (the load: shelves, posts and ware, not the brick; the thermocouple tube sees it), and an
8-node cylindrical side wall behind the face. One floor slab under the bottom zone and one lid slab over the top zone. The zones exchange heat by convection and
radiation, a share of each zone's power rises with the gas to the zone above (plume), cold air comes in at the bottom and leaves at the top (infiltration), and the top
has a small radiating opening. The thermocouple is the two-stage protection tube (bead inside a ceramic tube, 3.26 mm wire) and the reading is the bead minus a
per-zone offset (top 2.45 C). The whole plant is one implicit (backward Euler) system of 46 nodes, stable at any step. Other plants are untouched (gated by `cfg.ok4.on`).
Heat input per zone is the relay state times the element power, less a small drop with element temperature. The currents come from the log's per-zone
current, which the logger now sums from the CT channels in each zone's `ct_mask` (see the logger fix below): bottom 14.68 A, mid 14.34 A, top 13.38 A while on, at 240 V (assumed, the log has no voltage).

Eight fitted values (all inside their bounds; the bounds are wide: internal mass 1 to 300 kJ/K, `msb` 0.05 to 0.9, `hx` 0 to 80 W/m2K, radiative factor 0 to 3, plume share 0 to 1, infiltration 0 to 10 W/K, top opening 0 to 0.05 m2, tube term 500 to 30000 kg/m3, so a fit inside them says little about identifiability): internal mass (the load) 81.4 kJ/K, `msb` = the bottom zone's share of that mass 0.365 (the other two zones split the rest), `hx` = zone-to-zone convective exchange 23.0 W/m2K on 0.268 m2, radiative
zone exchange factor 0.226, plume share 0.317, infiltration 2.45 W/K, top opening 0.0269 m2, tube density term 9694 kg/m3 (an EFFECTIVE heat-capacity term of the two-stage tube, not a material density: no ceramic is that dense; round 5 refit; round 4 had 84.6 kJ/K, 0.373, 24.3, 0.215, 0.300, 2.56, 0.0280, 8675).
The round 5 refit follows a fix of the heat reconstruction: its 20 min chunks overlapped, 594 s had an on-fraction near 2 and 0.55 kWh (2.4 %) was counted twice, mostly in the climb.
Each window is now painted once (an on-fraction above 1 raises), the replay reference heater is the true per-zone maximum (i0 x 240 V) and the gate asserts no bin clips (largest bin 0.990). Fixed priors (wall thickness 76.2 mm K-23 firebrick, floor and
lid conductivity multipliers, face capacity, skin emissivity, ambient 8.5 C) are named constants with units and source in `sim_ownerkiln_values.inc` and `fit/final_params.json`.

## What the run can and cannot determine
Determined by the log: the heat capacity of the hot parts up to about 600 C, the near-full-power heat-up order of the three zones up to about 600 C, and the cool-down of the outer parts (6 h 07 min from the heat stop).
**Not determined:**
- infiltration and the top opening above 600 C (both grow with temperature, the run barely sees them), and the brick conductivity growth above 600 C;
- **the zone coupling.** The heating-only hold-out moves the zone exchange `hx` from 23 to 6.9 W/m2K and the radiative factor `Fx` from 0.226 to 0.04; the closed-loop 118 C hold gives the mid zone 0 duty (the real mid zone drew 0.028 of its window); the mid zone's autotune model is K 4242 C, tau 48086 s (the mid zone is held by its neighbours in the plant). The log shows only the near-full-power heat-up, where every zone ran at about the same duty. **How the zones act on each other under unequal duty is not validated.** Only the order of the zones in that logged heat-up is supported;
- the line voltage (240 V assumed; a mains swing of about plus or minus 4 % is about plus or minus 8 % element power), the load, and a sealed lower base.

**The brackets** (`low`, `nom`, `high`, `asrun`) vary exactly two things above 600 C: the growth of the infiltration and opening losses (the growth factor `xgrow`) and the brick loss multiplier. The growth factors are NOT fitted to data: low, nom and high were picked so that the 30 h full-power reach (minimum zone) falls in a believable range (design: about 1430 to 1470 C low, 1310 to 1370 C nom, 1200 to 1260 C high), "anchored to a believable reach, not to data". `asrun` keeps the fitted laws unchanged (the fitted T^4 and linear loss terms extended as they are; growth factor 1, brick loss 1).
The extra loss of the fit (infiltration 2.45 W/K at the bottom and a 0.0269 m2 opening at the top, 2.4 kW at 600 C) may be a propped lid, plugs out or a running vent; if the real run was in that state, `asrun` may be the real state of that kiln during the run.
**The brackets do not vary** internal mass, zone coupling, line voltage, or a sealed lower base loss. A result that does not change between brackets is therefore NOT shown to be robust: it is only insensitive to the two things the brackets vary.

| Bracket | Growth of infiltration and opening above 600 C (not fitted) | Brick loss | Meaning |
|---|---|---|---|
| low | x0.10 | x0.85 | tight kiln, picked to reach about 1450 C |
| nom | x0.18 | x1.0 | picked to reach about 1340 C; the default |
| high | x0.30 | x1.2 | leaky kiln, picked to reach about 1230 C |
| asrun | x1.0 | x1.0 | the fitted loss laws extended unchanged; may be the real state of the kiln during the run |

### Per-bracket prediction (30 h at full power, 60 s step; kiln maximum not limiting)
| Bracket | Reach bottom / mid / top (C) | Climb at 1000 to 1100 C (C/min) | Outer skin side / floor / lid (C) |
|---|---|---|---|
| low | 1480 / 1483 / 1464 | 1.61 / 1.61 / 1.54 | 199 / 160 / 197 |
| nom | 1367 / 1371 / 1345 | 1.43 / 1.41 / 1.30 | 189 / 151 / 185 |
| high | 1267 / 1271 / 1237 | 1.15 / 1.14 / 0.97 | 178 / 143 / 173 |
| asrun | 1038 / 1047 / 990 | never gets there | 148 / 118 / 140 |

Cone 6 (about 1222 C) is reachable on low, nom and high: **true by construction (the brackets were picked to reach there), not a prediction.** On asrun it is not reachable.

## Validation against the log
| Zone | Heating RMS / worst (C) | Cool-down RMS / worst (C) | Limit |
|---|---|---|---|
| bottom | 3.59 / 7.11 | 1.30 / 5.89 | heating 4.5 / 10, cool-down 3 / 8 |
| mid | 3.84 / 6.73 | 1.60 / 5.41 | same |
| top | 4.21 / 7.37 | 2.24 / 6.41 | same |

Outer skin at the heat stop: side 63 / 64 / 64 C, floor 34 C, lid 61 C (limit 40 to 120 C). Holdout checks (`fit/check_holdouts.py`, now computed by refitting from the current values, see its header): a fit without the last climb (t >= 12000 s) predicts that climb within 4.5 / 5.8 / 9.3 C RMS (limit 10), none of its values on a bound. **A fit on the heating only, started from the final values, predicts the cool-down badly: 13.7 / 23.0 / 22.5 C RMS, worst 15.6 / 28.4 / 29.4 C (limit 6 / 13): the hold-out limit is NOT met.** Round 4 reported 4.7 / 2.0 / 4.7 from a stored set with the radiative exchange on its bound (0); that set was not computed from the fit and the check no longer uses it. The honest result means the cool-down is not determined by the heating alone (it moves the zone exchange `hx` to 6.9 and the radiative factor to 0.04); no gate runs this check. The heating data alone does not separate stored heat from loss (a fit on the heating alone trades the two against each other), so the committed fit leans on the cool-down, which is the only part of the run that shows the loss. The earlier "passes" of this hold-out came from a stored set with one value on its bound, not from the fit. A 30 s step differs from a 1 s step by at most 1.8 C.

### Hold energy (reported, not tuned to pass)
The 118 C closed-loop hold in the plant is checked against what the elements delivered in the log (total, with the per-zone ratio): delivered fraction in the log 0.139 / 0.028 / 0.070,
in the closed-loop plant 0.105 / 0.000 / 0.030 (bottom / mid / top; ratios 0.75 / 0.00 / 0.42). **The total ratio is 0.57 (round 4: 0.62; still inside the pin). The brief's range 0.7 to 1.4 is NOT met**;
the Python prototype gave 0.59. The gate pins 0.50 to 0.70 so a change is caught. **The mid zone's zero hold duty is a plant artefact, not a prediction:** the model holds the mid zone with its neighbours' heat (convection, radiation and the plume), so the plant needs no mid element power at 118 C while the real mid zone drew 0.028 of its window in the log. **The total hold ratio 0.57 against the design's wanted 0.7 to 1.4 is NOT MET.** What this means: the plant under-predicts hold duty (about 0.57 of the real delivered energy in the 118 C hold, and none for the mid zone), so a test must not read a hold duty, a hold-energy figure or a cost from it as a prediction; a hold of the plant is easier than the kiln's.

## Replay gate `sim_ownerkiln`
The C plant is driven with the logged heat (rebuilt from the relay states, 30 s bins) and must match the committed Python replay `ownerkiln_replay.csv` within 1.0 C at every bin
on all three channels (actual max 0.138 / 0.048 / 0.068 C), and meet the fixed absolute limits above (`sim_ownerkiln_abs.inc`). It also checks the brackets' reach against
Python (3 C), the parameter bounds and the step size. The 8 fitted values come from `fit/refit.py`; one command refits them (README in `fit/`, numpy only, PcTools venv Python).

## Standard rows (round 6a)

Host simulation only, none of it verified on the kiln. Raw trimmed logs, same-plant gains files and `rows_summary.txt` (one line per row, every field below; regenerated in round 7 from the raw logs with the driver's own summarising code, no row re-run, see its header line) are in `docs/sim/data/ownerkiln/rows_r6/`; driver `ownerkiln_rows.py` (one invocation per bracket and sensor setting). The rows of rounds 4, 5b (`rows_r5b`, removed) and the old three-engine-zone one-zone rows are withdrawn (the true one-zone rows are in the "One-zone variant" section).

Setup of every row: **three control zones; kiln maximum 1355 C** (the owner device's `max_temp_c`; the harness default of 1300 C is moved by the test-only switches `KILN_TUBE_KILNMAX` / `RX_KILN_MAX`; no other row moves), so the engine's default test level is 0.7 x 1355 = **948.5 C**; wizard settings; real firmware mode (the first guard event of an autotune ends it); the cone 6 level is `t_test_c=1222.2` as the real start posted. Plant variant 3, brackets low / nom / high / asrun. Everything above about 600 C is extrapolation (the hottest logged reading is 598.0 C).
- **Sensor on** = a current sensor on every zone (the owner's kiln). The autotune mirror of the guards now gets the production guard 1 current relief on the heat-up (`KILN_ATHIGH_RELIEF=1`, the absolute 1.5 A floor and the peers' setpoints: `guard3_ct_apply`, `profile_executor.c`, always set by the real executor); round 5b omitted it, so its sensor-on autotune rows were not the sensor-on behaviour and are withdrawn. The sentence "sensor on equals sensor off because no autotune guard reads the sensor" was false and is removed.
- **Sensor off** = a kiln without current sensors (common). These rows are the behaviour of that class of kiln, labelled so; the guard 1 trip at 1217.7 C belongs to it.
- Flags are decoded with the firmware's own tables (`k_az_flag_names`, `k_az_res_flag_names`, `dashboard_autotune_http.c`); the driver parses them at run time and refuses to run if a mask in `autotune_engine.h` has no name; a run flag and a result flag with the same bit differ (0x4000 is REACH_STOP in a run, `operator_stop` in a result).
- **Saving an autotune result is all or nothing** (`autotune_az_accept.c`: "a REFUSED or withheld zone refuses the whole set"), and a result whose run flags include RELAY_SKIPPED, RELAY_TIME or T_TEST_BUDGET (and no other blocking flag, dwell measured, soaked) is **saveable on request only, never stored automatically** (`autotune_az_flags_save_on_request`, `autotune_engine.h`). Each autotune row carries "gains computed Kp/Ti" (a finite Kp and Ti exist; this says nothing about saving) and "storable: no / on request / automatic", derived by the driver with the same rule (`storable_class`, parsed from the firmware sources and pinned by `test_ownerkiln_rows.py`; the store bounds on K, tau and L are not mirrored). A firing uses the first relay autotune of the same bracket and sensor setting that computed gains for all three zones (cone 6 level first, then the default level; the harness `zones_from_at`) and its label says whether that set is saveable on request. "What-if, ATBOUND" = the shadow dwell-only set: the engine computes it ("shadow only, never used", `autotune_engine_allzones_relay.c` 1697 to 1706) and the device has no option to skip the relay, so a firing on it is **not something today's firmware can do**. Row labels name the result kind actually returned.
- The cone error is in cones (negative = short). Durations in hours and minutes.

### Autotune (all rows; sensor on has the guard 1 relief)
Result kinds are those returned (bottom / mid / top); "gains computed" lists Kp / Ti (s) of the zones that have them; whether today's firmware can save the set is in the "storable" field (no / on request / automatic; REFUSED zone = nothing is saved).

| Bracket | Sensor | Level | End and reason | T_test used | Run flags | Zone results | Guard trip (second, true sensor node bottom / mid / top) |
|---|---|---|---|---|---|---|---|
| low | on and off | cone 6 | DONE 14 h 30 min, "the 90 min dwell no longer fits the 16 h limit" | 1220 C | cp_no_curve, climb_done, reach_stop, t_test_budget (0x80400C) | REFUSED x3 [refused_reach_stop] | none |
| low | on and off | default | DONE 15 h 16 min, "dwell ended at the 4 h maximum without settling" | 948 C | ... dwell_done, not_soaked, relay_skipped, relay_time (0x41030E) | REFUSED x3 [refused_not_soaked] | none |
| nom | on | cone 6 | NOT DONE 14 h 17 min, engine abort "zone 3 or a neighbour: element weak or dead, or TC out of place", a FALSE verdict on a healthy plant after the 16 h budget hold lowered the level (AT-BUDGETDEAD below) | 1210 C | cp_no_curve, climb_done, t_test_budget (0x80000C) | REFUSED x3 [refused_aborted] | none (engine abort, no guard trip); storable: no |
| nom | off | cone 6 | NOT DONE 13 h 22 min | 1222 C | cp_no_curve, climb_done (0x00000C) | none | guard 1 "heating failed", ESP zone 0 at 13 h 22 min: rose 0.98 C in 5 min (need 2.50 C) at 1217.7 C; true 1218 / 1226 / 1207 C |
| nom | on and off | default | DONE 14 h 32 min, "relay measured: four settled cycles" | 948 C | cp_unconverged, cp_no_curve, climb_done, dwell_done, relay_done (0x4010E) | bottom REFUSED and top REFUSED [secant_k, gains_out_of_bounds, conservative, low_confidence (top also two_point)], mid FULL [secant_k, conservative, low_confidence, kp_clamped] | none; storable: **no, nothing is saved** (REFUSED / FULL / REFUSED: the two REFUSED zones refuse the whole set); gains computed for the mid zone only, 0.0350 / 342 |
| high | on and off | cone 6 | DONE 14 h 36 min, dwell ended at the 4 h maximum | 931 C (lowered by the climb detector) | cp_unconverged, cp_no_curve, hr_fired, dwell_done, not_soaked, relay_skipped (0x10346) | REFUSED x3 [refused_not_soaked] | none |
| high | on and off | default | DONE 15 h 12 min, "dwell measured at T_test" | 948 C | cp_unconverged, cp_no_curve, climb_done, dwell_done, relay_skipped (0x1010E) | SKIPPED x3 [tangent_l (top also two_point)] | none; storable: **on request** (RELAY_SKIPPED); gains computed 0.0187 / 3735, 0.0063 / 14502, 0.0214 / 3245 |
| asrun | on | cone 6 | DONE 9 h 59 min, "element weak or dead, or too slow for the 16 h limit: early stop" | 887 C | reach_stop (0x04000) | REFUSED x3 [refused_reach_stop] | none |
| asrun | off | cone 6 | NOT DONE 8 h 59 min | none | none | none | guard 1, ESP zone 2 at 8 h 59 min: rose 0.69 C in 5 min at 879.1 C; true 907 / 907 / 882 C |
| asrun | on | default | DONE 14 h 56 min, "dwell measured at T_test" | 805 C (lowered by the climb detector) | cp_unconverged, cp_no_curve, hr_fired, dwell_done, relay_skipped (0x10146) | SKIPPED x3 [tangent_l (bottom and top also two_point)] | none; storable: **on request** (RELAY_SKIPPED); gains computed 0.0211 / 3115, 0.0057 / 16915, 0.0242 / 2406 |
| asrun | off | default | NOT DONE 7 h 46 min | 805 C | cp_unconverged, cp_no_curve, hr_fired (0x00046) | none | guard 1, ESP zone 2 at 7 h 46 min: rose -0.99 C in 5 min at 799.2 C; true 804 / 815 / 802 C |

Peaks (hottest sensor): low 1230 / 955, nom 1228 (on) 1225 (off) / 955, high 939 / 954, asrun 917 (on) 909 (off) / 828 C. The shadow dwell-only autotune (relay step skipped) was run for nom (sensor on and off, both levels), low (both sensor settings, both levels) and asrun with the sensor off (both levels); **no shadow row was run for high, nor for asrun with the sensor on**. Where it was run it ends the same way as the relay autotune at the same level, except nom at the default level, which gives SKIPPED x3 (0.0182 / 4004, 0.0066 / 14703, 0.0198 / 3873; shadow set, not saveable by today's firmware, so its "storable" field reads "no"). Reviewer cross-check at a kiln maximum of 1300 C (one row, not kept in `rows_r6`): nom cone 6 sensor on DONE 13 h 49 min, run flags 0x8C (test_stop), REFUSED [refused_test_stop], no trip; at 1355 C the same row is the NOT DONE abort above. **The kiln maximum decides a race between two engine rules** (AT-BUDGETDEAD below): at 1300 C the out-of-band test_stop fires at 49,720 s (13 h 49 min), before the 16 h budget rule can lower the level; at 1355 C the run is about 1,000 s later, the budget rule fires first at 50,410 s (14 h 00 min) and its lowered level ends in a false "element weak or dead" abort at 51,450 s (14 h 17 min). So the cone 6 outcome of nom is not stable against a 55 C change of the kiln maximum.

### Cone 6 firing (h10 through the real profile executor)
| Bracket | Sensor | Gains | End | Cone error bottom / mid / top | Peak sensor node / ware (C) | Trips |
|---|---|---|---|---|---|---|
| nom | on | **what-if, ATBOUND**: shadow dwell-only set of the default level autotune (result kinds SKIPPED x3) | finished 16 h 13 min | -0.10 / -0.02 / -0.91 | 1192 / 1193 / 1178 and ware 1192 / 1192 / 1178 | none |
| nom | off | **what-if, ATBOUND** (same set) | FAULTED, aborted 10 h 34 min | -7.23 / -7.18 / -7.81 | 1098 / 1099 / 1091 and ware 1097 / 1097 / 1091 | guard 1 "heating failed" on all three zones at 38066 s (10 h 34 min): rose 2.48 C in 15 min (need 7.50 C); true sensor node 1097 / 1096 / 1091 C |
| high | on | **saveable on request** (RELAY_SKIPPED, the owner saves it): default level autotune (SKIPPED x3, relay skipped by the engine) | finished 14 h 46 min (short) | -5.01 / -5.04 / -6.34 | 1120 / 1124 / 1101 and ware 1119 / 1123 / 1101 | none |
| high | off | **saveable on request** (same set) | FAULTED, aborted 13 h 35 min | -6.32 / -6.48 / -7.62 | 1098 / 1098 / 1080 and ware 1098 / 1096 / 1079 | guard 1 "heating failed" on all three zones at 48878 s (13 h 35 min): rose 2.09 C in 15 min (need 2.25 C); true 1098 / 1093 / 1079 C |
| asrun | on | **saveable on request** (RELAY_SKIPPED): default level autotune (SKIPPED x3, T_test 805 C) | finished 14 h 19 min (the raw log shows only finished 1 / faulted 0; the peak sensor node is about 910 C, so the stall finish-short rule is the likely path, **not verified**) | -22.40 / -22.81 / -25.07 | 910 / 917 / 883 and ware 909 / 914 / 883 | none |
| low (on, off), asrun (off) | | no relay or shadow autotune of the bracket returned gains for all three zones in any variant | NOT RUN | | | |
No candle rows were run in round 6a.

### What the rows say, separated
**(a) Today's firmware on this plant, with current sensors (sensor on).**
- No bracket gives a saveable cone 6 level result: low and asrun end DONE with REFUSED (reach stop), nom ends in an engine abort at 14 h 17 min (no trip; a false "element weak or dead" verdict, AT-BUDGETDEAD), and high lowers T_test to 931 C and is refused (not soaked). Nothing ends in a guard trip. *Extrapolation above 600 C.*
- At the default level (948.5 C) high and asrun give a set that is **saveable on request** (RELAY_SKIPPED: the engine itself skipped the relay; the owner saves it, it is never stored automatically). **Nom stores nothing**: it computes gains for the MID zone only, bottom and top are withheld by the over-fire bounds (**ATBOUND**), and saving is all or nothing, so the one good zone is not saved either. Low gives nothing (refused, not soaked). *Extrapolation above 600 C. For ATBOUND: the measured relay period Tu 117 s is about 1.95 heater windows (60 s); that rests on the face capacity (a fixed prior, not fitted), so the width of the period is not established.*
- A cone 6 firing on those saveable-on-request gains (a what-if until the owner saves them): high finishes 5.0 to 6.3 cones short in 14 h 46 min; asrun finishes about 23 cones short (it reaches only about 910 C) in 14 h 19 min. Neither trips.

**(b) Without current sensors (sensor off).**
- The cone 6 autotune of nom and asrun ends in a guard 1 "heating failed" trip (nom at 13 h 22 min at a true 1218 / 1226 / 1207 C; asrun at 8 h 59 min at 907 C; at the default level asrun trips at 7 h 46 min at 805 C): a kiln without sensors cannot finish this autotune on these plants. *Extrapolation above 600 C.*
- A firing on the saveable-on-request high gains faults on guard 1 at 13 h 35 min, 6.3 to 7.6 cones short (with sensors the same firing finishes without a trip).

**(c) What-ifs (not what today's firmware does).**
- nom with the shadow dwell-only set (ATBOUND): the firing finishes cone 6 within 0.91 cone (top short) in 16 h 13 min with sensors, and faults on guard 1 at 10 h 34 min without. A fix of ATBOUND (fall back to the valid dwell-only set when the relay result is withheld) would let nom fire; today's firmware cannot.

**Firmware findings as they stand (all rest on extrapolation above 600 C):**
1. *No cone 6 level result on any bracket with the wizard settings.* The engine ends REFUSED or aborts (with sensors) or trips guard 1 (without). The REFUSED ends are the engine's own refusals, not a defect proven by this plant; the nom abort is the false verdict of finding 4.
2. *ATBOUND reproduced on nom (sensor on and off):* relay done, Tu about 1.95 heater windows (rests on the face capacity, a fixed prior that was not fitted), bottom and top REFUSED by `gains_out_of_bounds`, mid FULL; the valid dwell-only set exists but is a shadow value that the firmware never uses; the relay-period skip (under 2.4 heater windows predicted) did not fire.
3. *The no-sensor guard 1 trip:* a kiln without current sensors trips guard 1 at the top of the cone 6 climb (1217.7 C nom, 879.1 C asrun) and in a firing of the saveable-on-request high gains (13 h 35 min), where the same row with sensors does not. Without sensors the nom and asrun cone 6 autotunes trip; high and low do not trip at the cone 6 level.
4. *AT-BUDGETDEAD (candidate firmware finding, sim only):* **a budget hold that lowers the level, followed by a lagging zone that was fed by its neighbours, gives a false element-dead abort.** Mechanism, nom cone 6 sensor on, kiln maximum 1355 C: the run enters settle at 13 h 00 min (46,814 s); at 14 h 00 min (50,410 s) the 16 hour budget rule (`az_guard_budget_hold`, `autotune_engine_allzones.c`) lowers T_test from 1222.2 C to the top zone's reading 1210.4 C; bottom and mid, 10 and 17 C above the new level, cut their duty from 0.87 / 0.72 to 0.64 / 0.50; the top zone loses its neighbours' heat and falls from 1210.5 to 1202.8 C in 17 min while its commanded duty climbs from 0.81 to 0.97; at 51,450 s (14 h 17 min) the falling-at-full-command rule (`autotune_engine_allzones_guard.c`: window-mean command at least 0.95, at least 5 C below the setpoint, slope at or below -0.05 C/min) aborts with "zone 3 or a neighbour: element weak or dead". The plant is healthy, so the verdict is false. At a kiln maximum of 1300 C the same row runs about 1,000 s earlier and the out-of-band test_stop ends it at 49,720 s (13 h 49 min), before the budget window opens: the kiln maximum decides a race between two engine rules. It depends on the zone coupling (how much heat the top zone gets from its neighbours), which the log does not determine, and on extrapolation above 600 C; it is not shown on any other bracket.


## One-zone variant (ONEZ-PLANT, host simulation only)

The package now has a TRUE one-zone variant: the same fitted physics (all three element groups, the three thermal sections, the wall, floor and lid) under **one engine zone, one executor zone, one relay output that drives all three element groups together (about 3 x 3.6 kW at 240 V), one thermocouple** (the mid tube thermocouple; `KILN_OWNERKILN_ONEZ_TC=bottom|mid|top` picks another position) and at most one current sensor. `zone_count` is 1 in the plant configuration, so the engine, the executor, the guards and the Pico mirror all see one zone. It is not the old mapping (three engine zones with a duty-follow flag), which stays withdrawn.

**How it is built (test and sim files only).** `sim_kiln_ownerkiln_make_one_zone` (`sim_kiln_presets.c`) turns the three-zone ownerkiln configuration into the one-zone one: `zone_count` 1, `ok4.one_zone`, `ok4.tc_node`, and the share of each element group (`power_w[z] / power_w[0]`) so that the one duty `duty[0]` of the executor drives every group (`ok4_power`, `sim_plant.c`). The coupled implicit system is untouched; `state->ok4_t[0..2]` (hot face) and `[3..5]` (internal mass) stay the TRUE temperature of the bottom, mid and top section whatever the single loop sees. `state->zone[0]` is the view of the thermocouple's section (so every harness reads the thermocouple as zone 0). A two-zone request, an unknown thermocouple position and a request on a non-ok4 or already one-zone configuration are refused. Every other plant, and the three-zone ownerkiln, is bit-identical to before (outputs diffed against a build of origin/dev, see the end of this section).

**Switches.** `sim_tube_study`: `KILN_ONEZONE=1` with `KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=3` (as for every plant it also prints a `ONEZ_SECTIONS autotune:` line, the peak TRUE face temperature of the three sections, and with `KILN_ORACLE_RXZ=1` the `RXORACLE` line); `sim_realexec`: `RX_ONEZONE=1 RX_VARIANT=3` (prints `ONEZ_SECTIONS true face node ...`: the cone error of each true section and its peak). Rows: `python docs/sim/data/ownerkiln/ownerkiln_rows.py <exe dir> --out DIR --bracket low|nom|high|asrun --ct on|off --zones 1 [--tc bottom|mid|top]`; `--zones 2` (or any count other than 1 and 3) is refused, `--tc` is refused for three zones.

**Replay sanity (the one-zone build is the same physics, not a new fit).** `sim_ownerkiln` drives the three-zone plant and the one-zone plant with the logged WHOLE-KILN mean duty of the 2026-12-24 run (the sum of the three zones' bin power over the sum of the three reference powers, per 30 s bin, 1,335 bins) and compares: the three true section face temperatures stay within **0.0000 C** of the three-zone replay under the same common duty at every bin, and the thermocouple reading within **0.0000 C**, for the thermocouple at the bottom, the mid and the top (stated tolerance 0.05 C, pinned by the host test; the two are the same equations, so the number is the proof of the mapping, not of the fit). For context (not a gate): under one common duty the three sections of the kiln spread by up to **55.4 C**, and the common-duty three-zone replay differs from the logged readings by at most 30.3 / 16.5 / 19.1 C (bottom / mid / top), because the real run drove unequal duties; the fit itself is unchanged and still validated per zone.

**Rows.** One bracket (low / nom / high / asrun), sensor on (`KILN_TUBE_CT=1`, `KILN_ATHIGH_RELIEF=1`) and off, kiln maximum 1355 C (`KILN_TUBE_KILNMAX=1355`, default level 948.5 C), mid thermocouple, real firmware mode, wizard settings only. Per bracket and sensor setting: the all-zones autotune at the cone 6 level (1222.2 C) and at the default level; h10 firings (hold 10 min) to cone 6 and to cone 04, each with the **oracle** gains and with the gains of the autotune result (the first set with finite gains, cone 6 level first). Raw trimmed logs, the gains files and `rows_summary_1z.txt` are in `docs/sim/data/ownerkiln/rows_onez/`; `onez_table.py` regenerates `rows_table.md` from the summary. Everything above 600 C is extrapolation (the hottest logged reading is 598.0 C); the four brackets span the unknown and the rows do not say which one is right.

- *The oracle.* The three-zone oracle of the m1 harness (`m1_truth`, Tyreus-Luyben on the plant's exact ultimate point) needs the linearisation helpers, which the ok4 plant does not have, so there is NO oracle for any ownerkiln plant (its gains are NaN) and no three-zone ownerkiln row used one. For the one-zone rows a closed-loop oracle was added (`step_oracle`, `sim_tube_study.c`, default off): the plant held at the duty whose steady reading is T_test, a continuous proportional controller on the thermocouple reading, the ultimate gain found by bisection on the gain at which the oscillation stops decaying, then Kp = Ku / 2.2 and Ti = 2.2 Tu. It is the ultimate point of a CONTINUOUS duty (no 60 s heater window): the periods are 37 to 138 s (below two heater windows), so these gains (Kp 2.4 to 3.4 duty per C against 0.015 to 0.019 from the autotune) are not a set the real heater window supports; they are a reference, PID only (no feed-forward model), not a tuning. State this when quoting a row that uses them.
- *CT on and off give identical autotune and identical autotune-gain firings* in every one-zone row (the sensor changes only guard 1's relief corner and guard 3's evidence): see the table. The CT amplitude is the harness constant (14 A while the zone's relay is on), one element group's current, not the sum of three; at most one sensor means one reading for the one zone.
- *J7.* `RX_ONEZONE=1` keeps the harness's one-zone convention: the Pico's J7 reads the same sensor as the zone (no separate usable J7), which is the single-thermocouple kiln the owner describes.

Full tables (generated by `onez_table.py`, copy in `rows_onez/rows_table.md`):

#### Autotune (one zone, thermocouple mid; time, T_test, true face peak bottom / mid / top, result, gains Kp / Ti, run flags)

| bracket | sensor | level | end state, time | T_test C | true peak bot / mid / top C | result kind and flags | Kp / Ti s | storable | run flags | guard trip |
|---|---|---|---|---|---|---|---|---|---|---|
| asrun | off | cone 6 (1222.2 C) | DONE, 10 h 53 min | 960 | 947 / 963 / 916 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0183/3041 | on request | cp_no_curve|hr_fired|dwell_done|relay_skipped|relay_done | none |
| asrun | off | default (948.5 C) | DONE, 10 h 58 min | 948 | 935 / 951 / 906 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0186/3391 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| asrun | on | cone 6 (1222.2 C) | DONE, 10 h 53 min | 960 | 947 / 963 / 916 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0183/3041 | on request | cp_no_curve|hr_fired|dwell_done|relay_skipped|relay_done | none |
| asrun | on | default (948.5 C) | DONE, 10 h 58 min | 948 | 935 / 951 / 906 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0186/3391 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| high | off | cone 6 (1222.2 C) | DONE, 14 h 09 min | 1163 | 1157 / 1165 / 1136 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0171/4530 | on request | cp_no_curve|hr_fired|dwell_done|relay_skipped|relay_done | none |
| high | off | default (948.5 C) | DONE, 10 h 57 min | 948 | 937 / 956 / 932 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0157/4871 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| high | on | cone 6 (1222.2 C) | DONE, 14 h 09 min | 1163 | 1157 / 1165 / 1136 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0171/4530 | on request | cp_no_curve|hr_fired|dwell_done|relay_skipped|relay_done | none |
| high | on | default (948.5 C) | DONE, 10 h 57 min | 948 | 937 / 956 / 932 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0157/4871 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| low | off | cone 6 (1222.2 C) | DONE, 13 h 58 min | 1222 | 1218 / 1227 / 1211 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0150/5539 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| low | off | default (948.5 C) | DONE, 12 h 44 min | 948 | 937 / 957 / 942 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0145/5578 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| low | on | cone 6 (1222.2 C) | DONE, 13 h 58 min | 1222 | 1218 / 1227 / 1211 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0150/5539 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| low | on | default (948.5 C) | DONE, 12 h 44 min | 948 | 937 / 957 / 942 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0145/5578 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| nom | off | cone 6 (1222.2 C) | DONE, 14 h 32 min | 1222 | 1217 / 1225 / 1203 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0160/4894 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| nom | off | default (948.5 C) | DONE, 12 h 43 min | 948 | 937 / 956 / 938 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0150/5267 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| nom | on | cone 6 (1222.2 C) | DONE, 14 h 32 min | 1222 | 1217 / 1225 / 1203 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0160/4894 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| nom | on | default (948.5 C) | DONE, 12 h 43 min | 948 | 937 / 956 / 938 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0150/5267 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |

#### Firings (h10, one zone, thermocouple mid; cone error in cones at the thermocouple's true node, then top / mid / bot true sections)

| bracket | sensor | cone | gains | end state, time | cone at TC | top / mid / bot | peak true top / mid / bot C | trips (guard, time) | abort reason |
|---|---|---|---|---|---|---|---|---|---|
| asrun | off | 04 | autotune | FAULTED and aborted, 12 h 59 min | -0.62 | -2.92 / -0.62 / -1.12 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 46733 s = 12 h 59 min | fault abort (see the trip) |
| asrun | off | 6 | autotune | FAULTED and aborted, 10 h 54 min | -11.89 | -16.40 / -11.89 / -12.92 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 39244 s = 10 h 54 min | fault abort (see the trip) |
| asrun | on | 04 | autotune | FAULTED and aborted, 12 h 59 min | -0.62 | -2.92 / -0.62 / -1.12 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 46733 s = 12 h 59 min | fault abort (see the trip) |
| asrun | on | 6 | autotune | FAULTED and aborted, 10 h 54 min | -11.89 | -16.40 / -11.89 / -12.92 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 39244 s = 10 h 54 min | fault abort (see the trip) |
| asrun | off | 04 | oracle | FAULTED and aborted, 0 h 10 min | -inf | -inf / -inf / -inf | 135 / 133 / 108 | guard 3 (G3 runaway/weld) at 606 s = 0 h 10 min | fault abort (see the trip) |
| asrun | off | 6 | oracle | FAULTED and aborted, 0 h 10 min | -inf | -inf / -inf / -inf | 153 / 152 / 125 | guard 3 (G3 runaway/weld) at 587 s = 0 h 10 min | fault abort (see the trip) |
| asrun | on | 04 | oracle | FAULTED and aborted, 12 h 44 min | -0.62 | -2.92 / -0.62 / -1.12 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 45861 s = 12 h 44 min | fault abort (see the trip) |
| asrun | on | 6 | oracle | FAULTED and aborted, 10 h 39 min | -12.21 | -16.71 / -12.21 / -13.27 | 974 / 1027 / 1016 | guard 1 (G1 heating failed) at 38363 s = 10 h 39 min | fault abort (see the trip) |
| high | off | 04 | autotune | finished, 10 h 48 min | -0.01 | -1.07 / -0.01 / -0.62 | 1031 / 1057 / 1043 | none | none |
| high | off | 6 | autotune | finished, 11 h 52 min | +0.79 | -1.16 / +0.79 / +0.29 | 1182 / 1211 / 1205 | none | none |
| high | on | 04 | autotune | finished, 10 h 48 min | -0.01 | -1.07 / -0.01 / -0.62 | 1031 / 1057 / 1043 | none | none |
| high | on | 6 | autotune | finished, 11 h 52 min | +0.79 | -1.16 / +0.79 / +0.29 | 1182 / 1211 / 1205 | none | none |
| high | off | 04 | oracle | FAULTED and aborted, 0 h 10 min | -inf | -inf / -inf / -inf | 133 / 131 / 106 | guard 3 (G3 runaway/weld) at 606 s = 0 h 10 min | fault abort (see the trip) |
| high | off | 6 | oracle | FAULTED and aborted, 0 h 10 min | -inf | -inf / -inf / -inf | 153 / 152 / 125 | guard 3 (G3 runaway/weld) at 589 s = 0 h 10 min | fault abort (see the trip) |
| high | on | 04 | oracle | finished, 10 h 15 min | -0.05 | -1.12 / -0.05 / -0.67 | 1032 / 1058 / 1044 | none | none |
| high | on | 6 | oracle | finished, 11 h 47 min | +0.79 | -1.15 / +0.79 / +0.30 | 1183 / 1212 / 1206 | none | none |
| low | off | 04 | autotune | finished, 10 h 46 min | -0.01 | -0.67 / -0.01 / -0.69 | 1042 / 1058 / 1042 | none | none |
| low | off | 6 | autotune | finished, 10 h 07 min | -0.00 | -1.08 / -0.00 / -0.74 | 1196 / 1212 / 1202 | none | none |
| low | on | 04 | autotune | finished, 10 h 46 min | -0.01 | -0.67 / -0.01 / -0.69 | 1042 / 1058 / 1042 | none | none |
| low | on | 6 | autotune | finished, 10 h 07 min | -0.00 | -1.08 / -0.00 / -0.74 | 1196 / 1212 / 1202 | none | none |
| low | off | 04 | oracle | FAULTED and aborted, 0 h 10 min | -inf | -inf / -inf / -inf | 135 / 133 / 108 | guard 3 (G3 runaway/weld) at 606 s = 0 h 10 min | fault abort (see the trip) |
| low | off | 6 | oracle | FAULTED and aborted, 0 h 10 min | -inf | -inf / -inf / -inf | 153 / 152 / 125 | guard 3 (G3 runaway/weld) at 589 s = 0 h 10 min | fault abort (see the trip) |
| low | on | 04 | oracle | finished, 10 h 02 min | -0.17 | -0.83 / -0.17 / -0.87 | 1043 / 1060 / 1043 | none | none |
| low | on | 6 | oracle | finished, 9 h 52 min | -0.04 | -1.12 / -0.04 / -0.79 | 1197 / 1214 / 1203 | none | none |
| nom | off | 04 | autotune | finished, 10 h 41 min | -0.01 | -0.83 / -0.01 / -0.66 | 1038 / 1058 / 1043 | none | none |
| nom | off | 6 | autotune | finished, 10 h 21 min | +0.06 | -1.36 / +0.06 / -0.58 | 1190 / 1212 / 1203 | none | none |
| nom | on | 04 | autotune | finished, 10 h 41 min | -0.01 | -0.83 / -0.01 / -0.66 | 1038 / 1058 / 1043 | none | none |
| nom | on | 6 | autotune | finished, 10 h 21 min | +0.06 | -1.36 / +0.06 / -0.58 | 1190 / 1212 / 1203 | none | none |
| nom | off | 04 | oracle | FAULTED and aborted, 0 h 10 min | -inf | -inf / -inf / -inf | 137 / 134 / 110 | guard 3 (G3 runaway/weld) at 606 s = 0 h 10 min | fault abort (see the trip) |
| nom | off | 6 | oracle | FAULTED and aborted, 0 h 10 min | -inf | -inf / -inf / -inf | 153 / 152 / 125 | guard 3 (G3 runaway/weld) at 587 s = 0 h 10 min | fault abort (see the trip) |
| nom | on | 04 | oracle | finished, 10 h 06 min | -0.17 | -1.00 / -0.17 / -0.84 | 1039 / 1059 / 1043 | none | none |
| nom | on | 6 | oracle | finished, 10 h 14 min | +0.01 | -1.42 / +0.01 / -0.64 | 1191 / 1213 / 1204 | none | none |


**What the one-zone rows say** (all above 600 C extrapolated; separated from what is firmware):
- **Every one-zone autotune finishes (16 of 16 DONE, no guard trip, sensor on or off).** Cone 6 level: low 13 h 58 min (T_test 1222 C), nom 14 h 32 min (1222 C), high 14 h 09 min (T_test lowered to 1163 C by the climb detector, flag hr_fired), asrun 10 h 53 min (T_test 960 C, hr_fired); default level 10 h 57 min to 12 h 44 min (948 C). Every result is kind SKIPPED (the relay result was skipped by the engine, RELAY_SKIPPED), so each is **saveable on request only, never stored automatically**; Kp 0.0145 to 0.0186, Ti 3041 to 5578 s. The three-zone plant on the same brackets gives no cone 6 level result at all (REFUSED or abort), so the one-zone kiln is the easier case for the autotune here. *Extrapolation above 600 C.*
- **The sensor setting changes nothing in the one-zone rows**: autotune and autotune-gain firings are identical with and without current sensors (the three-zone nom and asrun no-sensor guard 1 trips in the cone 6 autotune do not appear in one zone; the cause was not isolated).
- **The true spread the single loop cannot see.** At the autotune peak the mid section is the hottest (nom cone 6 level: bottom 1217, mid 1225, top 1203 C; default level 937 / 956 / 938 C). In a finished cone 6 firing with the thermocouple at mid and the thermocouple's cone error within +-0.35 (low, nom: -0.00 and +0.06), the top section is **1.08 to 1.36 cones short** (low, nom, high) and the bottom **0.58 to 0.74 short** (low, nom; high +0.29); cone 04: top 0.67 to 1.07 short, bottom 0.62 to 0.69 short (nom, low, high). The loop cannot correct it, nothing in the firmware sees it, and a cone pack at the top would read cooler than the thermocouple by the amounts above. This is the plant's prediction under one duty and one extrapolated bracket, not a measurement.
- **Gains.** With the autotune result's gains: low and nom finish cone 6 and cone 04 within 0.06 cone at the thermocouple (10 h 07 min to 10 h 46 min); high finishes cone 04 at -0.01 and cone 6 at **+0.79** (see finding 1); asrun faults on guard 1 (below). The closed-loop oracle gains (a continuous-duty reference, see above) finish with the sensor on within 0.17 cone at the thermocouple on low, nom and high cone 04, and +0.79 on high cone 6; with the sensor off they trip guard 3 (below).
- **asrun cannot be fired to cone 6 or even cone 04 by this plant**: it reaches only about 1029 C at the mid section; guard 1 "heating failed" ends the cone 6 firing at 10 h 54 min (cone error -11.9, 1029 C) and the cone 04 firing at 12 h 59 min (-0.6, short of 1057 C). The plant cannot get there, so the trip is the right verdict (the same stall as the three-zone asrun rows).

**Findings from the one-zone rows (candidates for the firmware owner; none was fixed; all rest on extrapolation above 600 C):**
1. *(MEDIUM) Over-fire above +0.35 cone: the high bracket's cone 6 firing ends +0.79 cone at the thermocouple's true node (both gain sets, sensor on or off; peak 1211 C, target 1212.8 C), the bottom +0.29, the top -1.16.* The run takes 11 h 52 min against about 10 h 20 min for nom; a likely mechanism (NOT isolated): the high-loss kiln cannot hold the 60 C/h ramp at the top of the climb, the ramp slows, and the longer time at 1100 to 1200 C adds heat work against a plan that assumed 60 C/h. The three-zone rows show the same kiln 5 to 6 cones SHORT (their gains come from a different, three-loop autotune). Evidence: `rows_onez/fire_fire6_autotune_high_cton_1z_mid.txt`, `fire_fire6_oracle_high_cton_1z_mid.txt`.
2. *(MEDIUM, a property of one thermocouple, not a defect of this firmware)* The unmetered sections end 0.6 to 1.4 cones short of the metered one (top and bottom, every bracket that fires). Reported so a single-thermocouple kiln is not read as "cone 6 reached everywhere" because the thermocouple says so.
3. *(LOW) Guard 3 false "welded relay" with no current sensor on unrealistic gains:* the continuous-duty oracle gains (Kp 2.4 to 3.4 duty per C) give the first heat-up a command that is off for 274 to 420 s while the reading still rises 15 to 20 C (the cold tube lag is about 437 s, docs/sim/TUBE_LAG_STUDY.md), and guard 3's no-sensor path faults at 587 to 606 s (0 h 10 min) on low, nom, high and asrun. With the sensor on there is no trip. The autotune can never produce such gains, so this is a note about guard 3's sensitivity to a hot start on an aggressive loop, not a defect shown on a reachable configuration.
4. *(INFO)* No false trip, no wrong abort, nothing "saved" and no AT-BUDGETDEAD occurred in any one-zone autotune row (the 16 h cap was never reached: the longest run is 14 h 32 min); the three-zone cone 6 abort of nom does not occur here.


**Limits of the one-zone variant.**
- The same limits as the three-zone package apply: nothing above about 600 C was observed; voltage and firebrick data are assumed; hold energy NOT MET and the hold-out FAIL; the mid zone's zero hold duty is a plant artefact; zone interaction under unequal duty is not validated, which matters less here because one duty drives all three groups (the interaction that remains is the plant's own conduction between sections, which is what gives the spread).
- One relay for all three groups is a mapping, not a measurement of the owner's single-thermocouple kilns: their element layout, wiring and the real spread are not known. The spread rows (top / mid / bot) are the plant's prediction under one duty and one bracket's extrapolation.
- The cone error at the thermocouple is the heat work of the TRUE hot face node of the thermocouple's section (the same node every ownerkiln firing row uses), not of a cone pack; the other sections' cone errors are the same quantity for their nodes. The unmetered sections are not controlled by anything.
- The oracle is a continuous-duty reference (above). Only the mid thermocouple was run in the rows; the bottom and top positions exist (`KILN_OWNERKILN_ONEZ_TC`, the driver's `--tc`) and run, but no rows were generated for them.
- No cone 10 firing, no candle, no cool-down above 600 C, no fault injection (the TC faults and weak elements of a one-zone plant apply to the one relay and the thermocouple's section only) were run.


## Round 7 changes (Opus review 3)
The words "stored" and "storable" are replaced by "saveable on request" and "nothing is saved (all or nothing)" where the firmware's save rule says so, the driver prints "gains computed" and a "storable" field derived by that rule, the nom cone 6 sensor-on abort is described by its mechanism (AT-BUDGETDEAD), the round 4 summary and the candle files are removed, and the logger text below is current.

## Round 6a changes to the rows (Opus review 2)
One-zone rows and ONEZ-G3 withdrawn (harness artefact: see "Limits for test authors"); sensor-on autotune rows re-run with the guard 1 relief; kiln maximum 1355 C; gains labels by the result kind returned (round 5b labelled the high firing gains "relay-checked" although the relay was skipped); the TRIP line prints the true sensor node at the end of the line so `RUN-FAULT: (.*)` scripts under `docs/sim/data/` keep matching.

## Logger fix (2026-12-24)
`kiln_run_logger.py` first wrote `z{i}_amps` from CT channel i, which are not zones, so the 2026-12-24 run's per-zone amps were wrong. It now writes `z{i}_zone_amps` as the SUM of the CT channels in each zone's `ct_mask` (from the zones configuration, the way the device does: `zone_sweep_hw_sample_current`) and keeps the raw channels as `ct{i}_amps`; `/api/zones/ct_channel_map` zone[] holds relay indices and is not read. A logger restart whose CSV header differs writes a new `readings_N.csv` beside `readings.csv` (the refit refuses such a folder). The existing run's CSV is not rewritten; the fit takes the corrected currents from `final_params.json`. In the harness, a captured trip text now ends with the true-node suffix ("[true sensor node a b c C]"), which the rows driver reads.

## Limits
- Nothing above about 600 C was observed (the hottest reading in the log is 598.0 C; the run was stopped by order). The brackets span the unknown; the rows do not say which one is right.
- Voltage 240 V is assumed; the firebrick data are catalogue values.
- The hold-energy total is 0.57 against the 0.7 to 1.4 target: NOT MET; the mid zone's zero hold duty is a plant artefact.
- The heat-only hold-out FAILS its limit (13.7 / 23.0 / 22.5 C RMS against 6 / 13 C).
- The plant does not model moisture, so the first-hour behaviour of a damp kiln is not covered.
- **One-zone variant:** the OLD one-zone mapping (three engine zones, only `duty_follow_zone0` set: zone 2 read the top thermocouple and drove nothing, guard 3 and REACH_STOP judged a disconnected zone) and its rows and the ONEZ-G3 finding stay withdrawn. The TRUE one-zone plant (one engine and executor zone, one relay on all three element groups, one thermocouple) exists since ONEZ-PLANT: see "One-zone variant" below. The preset and the rows driver refuse any zone count other than 1 and 3. Everything it reports above 600 C is extrapolation.

## Limits for test authors
What a test or a study MAY conclude from this plant:
- the ORDER of the zones in the logged near-full-power heat-up (which zone lags, which leads) and nothing about zone interaction under unequal duty (not validated, see above);
- lag-driven behaviour up to about 600 C (first responses, tube lag, guard 1 / 3 timing that depends on lag);
- how sensitive a guard's timing or a rule is to the two things the brackets vary (growth of infiltration and opening loss, brick loss). A result that does not change between brackets is insensitive to those two, not shown to be robust: internal mass, zone coupling, voltage and a sealed lower base are not varied.

What it MAY NOT conclude:
- the ABSOLUTE reach (which temperature the real kiln gets to, or whether it gets to cone 6): the brackets disagree by hundreds of degrees (reach 1038 to 1480 C); "cone 6 reachable on low, nom and high" is true by construction;
- a cone accuracy claim (cone error, over- or under-fire in cones) at the level of a firing above about 600 C;
- the hold duty of the mid zone, or any hold-energy, hold-duty or cost figure (total ratio 0.57 of the wanted 0.7 to 1.4: NOT MET; mid zone zero is an artefact);
- anything that depends on ONE bracket only: a finding that holds in nom but not in low, high and asrun is a finding about that bracket's extrapolation, not about the kiln;
- anything about a one-zone kiln EXCEPT from the one-zone variant below (never from the withdrawn three-engine-zone mapping); and from that variant only what its section says it may: the spread between the sections under one duty and the behaviour of the single loop, as predictions under one extrapolated bracket;
- what the firmware does with the shadow dwell-only set: that is a what-if for an ATBOUND fix.
