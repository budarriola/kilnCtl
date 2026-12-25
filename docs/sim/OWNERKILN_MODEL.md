# ownerkiln: the owner's real kiln as a named sim plant (2026-12-24 run, round 4)

Host simulation only. No board or kiln was touched. Every input is the logged run `logs/kiln_runs/autotune_2026-12-24/` (read-only, copied once per fit).
Plant name: `ownerkiln` (nominal bracket), `ownerkiln_low`, `ownerkiln_nom`, `ownerkiln_high`, `ownerkiln_asrun` (`sim_kiln_preset_by_name`); in the harnesses it is variant 3
(`RX_VARIANT=3`, `KILN_OWNERREAL_VARIANTS=3`). Zone order in the sim: 0 bottom, 1 middle (J7), 2 top (log z2 / z1 / z0).

**Read this first.** The run was stopped by order at about 675 C (the fit's own data reaches about 600 C) and then cooled for 6 h 07 min. **Everything above about 675 C is extrapolation**, and the run cannot decide how fast the
real kiln loses heat above that. So the plant comes in four brackets. Rows run on the brackets are predictions with a range, not a measurement.
Every statement here is a sim prediction, not verified on the kiln.

## History (rounds 1 to 3, one paragraph)
Round 1 fitted one lumped node per zone, round 2 added a wall slab and a moisture sink, round 3 fitted the raw thermocouple channels and the heat the elements actually
delivered (rebuilt from the relay states) and added water and a lid bracket. Round 3 missed its accuracy targets (13 of 25 values on a bound, full-power steady 1530 to
1710 C). Round 4 replaces it: fewer fitted values, a reviewed structure, a fixed absolute gate. The round 3 water, lid bracket and multipliers are removed.

## What the model is
Per zone: a hot-face node H (the heating elements and the inner brick face), an internal-mass node M (the load: shelves, posts and ware, not the brick; the thermocouple tube sees it), and an
8-node cylindrical side wall behind the face. One floor slab under the bottom zone and one lid slab over the top zone. The zones exchange heat by convection and
radiation, a share of each zone's power rises with the gas to the zone above (plume), cold air comes in at the bottom and leaves at the top (infiltration), and the top
has a small radiating opening. The thermocouple is the two-stage protection tube (bead inside a ceramic tube, 3.26 mm wire) and the reading is the bead minus a
per-zone offset (top 2.45 C). The whole plant is one implicit (backward Euler) system of 46 nodes, stable at any step. Other plants are untouched (gated by `cfg.ok4.on`).
Heat input per zone is the relay state times the element power, less a small drop with element temperature. The currents come from the log through the device's
`ct_channel_map` (see the logger fix below): bottom 14.68 A, mid 14.34 A, top 13.38 A while on, at 240 V (assumed, the log has no voltage).

Eight fitted values (all inside their bounds, 0 of 8 on a bound): internal mass (the load) 81.4 kJ/K, `msb` = the bottom zone's share of that mass 0.365 (the other two zones split the rest), `hx` = zone-to-zone convective exchange 23.0 W/m2K on 0.268 m2, radiative
zone exchange factor 0.226, plume share 0.317, infiltration 2.45 W/K, top opening 0.0269 m2, tube density 9694 kg/m3 (round 5 refit; round 4 had 84.6 kJ/K, 0.373, 24.3, 0.215, 0.300, 2.56, 0.0280, 8675).
The round 5 refit follows a fix of the heat reconstruction: its 20 min chunks overlapped, 594 s had an on-fraction near 2 and 0.55 kWh (2.4 %) was counted twice, mostly in the climb.
Each window is now painted once (an on-fraction above 1 raises), the replay reference heater is the true per-zone maximum (i0 x 240 V) and the gate asserts no bin clips (largest bin 0.990). Fixed priors (wall thickness 76.2 mm K-23 firebrick, floor and
lid conductivity multipliers, face capacity, skin emissivity, ambient 8.5 C) are named constants with units and source in `sim_ownerkiln_values.inc` and `fit/final_params.json`.

## What the run can and cannot determine
Determined: the heat capacity of the hot parts and how heat moves between zones up to about 600 C, and the cool-down of the outer parts (6 h 07 min from the heat stop).
Not determined: infiltration and the top opening above 600 C (both grow with temperature, the run barely sees them) and the brick conductivity growth above 600 C.
The brackets scale exactly those growth terms.

| Bracket | Growth of infiltration and opening above 600 C | Brick loss | Meaning |
|---|---|---|---|
| low | x0.10 | x0.85 | tight kiln, best case |
| nom | x0.18 | x1.0 | the fit's own estimate, the default |
| high | x0.30 | x1.2 | leaky kiln |
| asrun | x1.0 | x1.0 | the loss terms exactly as seen at 600 C, extended unchanged (worst case, not a prediction) |

### Per-bracket prediction (30 h at full power, 60 s step)
| Bracket | Reach bottom / mid / top (C) | Climb at 1000 to 1100 C (C/min) | Outer skin side / floor / lid (C) |
|---|---|---|---|
| low | 1480 / 1483 / 1464 | 1.61 / 1.61 / 1.54 | 199 / 160 / 197 |
| nom | 1367 / 1371 / 1345 | 1.43 / 1.41 / 1.30 | 189 / 151 / 185 |
| high | 1267 / 1271 / 1237 | 1.15 / 1.14 / 0.97 | 178 / 143 / 173 |
| asrun | 1038 / 1047 / 990 | never gets there | 148 / 118 / 140 |

Cone 6 (about 1222 C) is reachable on low, nom and high, only barely on high.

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

## Standard rows (round 5b, real firmware, wizard settings, host sim)

All rows below are NEW (round 5b, run on the round 5 refitted plant, `docs/sim/data/ownerkiln/rows_r5b/`, driver `ownerkiln_rows.py`, one invocation per bracket, zone count and sensor setting;
trimmed raw logs `at_*`, `fire_*`, the same-plant gains `gains_*` and `rxfile_*`, the one-line summaries `rows_summary.txt`). Host simulation only, none of it verified on the kiln.
The rows of the earlier table (round 4) are gone: they used another plant's gains, no current sensor, the default test level and a hand-written flag table.

What is different from round 4 (the Opus review's findings, all fixed in the driver):
1. **Flags** are decoded with the firmware's own tables: `k_az_flag_names` (run flags, `drivers/http/dashboard_autotune_http.c:44`) and `k_az_res_flag_names` (per-zone result flags, same file line 64), with the masks of
   `drivers/control/autotune_engine.h:694-775`. The driver parses both at run time (`load_flag_tables`); `tools/PcTools/tests/test_ownerkiln_rows.py` pins that its tables equal the firmware's and that the run flags and the result
   flags are decoded with the right table (the same bit means different things: 0x4000 is REACH_STOP in a run and `operator_stop` in a result). Round 4 decoded the result flags with the run table.
2. **Sensor setting.** Every row is run with the current-sensor path on every zone (autotune `KILN_TUBE_CT=1`, firing the executor default) and with it off (autotune unset, firing `RX_NOCT=1`). The owner's kiln has a sensor on every zone; kilns without are common.
3. **Gains.** A firing row uses gains produced on the same plant, bracket and sensor setting, in this order: the relay-checked result of the cone 6 level autotune; its dwell-only set (the same autotune with the relay step skipped,
   `KILN_TUBE_NORELAY=1`); and, when the cone 6 level autotune ended with no gains at all, the relay-checked result, then the dwell-only set, of the same plant's autotune at the DEFAULT level (910 C), which is labelled on the row. A bracket with no gains in any variant has its firing row NOT RUN. No foreign gains anywhere.
4. **Level.** The autotune is started at the cone 6 level the way the real start was: the zones page posts `t_test_c=1222.2` for cone 6 (`zones_page.html:4069`; the real run's `t_test_stated_c` was 1222.2), the harness passes `KILN_TUBE_TTEST=1222.2`.
5. **One-zone** rows (the kiln as one control zone on the three-zone plant) are kept for nom and asrun, sensor on and off.
6. Trips are listed with the plant's true sensor node of every zone at that second. The autotune rows log one peak (hottest sensor); the sensor node and the ware (internal mass) peaks per zone are printed for the firing rows only.

Durations in h and min. Cone error bottom / mid / top (negative = short). The 3-zone autotune rows are identical with the sensor on and off in every bracket (no guard of the autotune reads the sensor in these runs), so one line each; the firing and the one-zone rows differ and are given separately.

### Autotune at the cone 6 level (3 zones, 1222.2 C stated; sensor on = off)
| Bracket | End | Run flags | Zone results | Peak | Guard trip (true sensor node bottom / mid / top then) |
|---|---|---|---|---|---|
| low | DONE 14 h 30 min, T_test 1220 C, "the 90 min dwell no longer fits the 16 h limit" | cp_no_curve, climb_done, reach_stop, t_test_budget | all three REFUSED [refused_reach_stop] | 1230 C | none |
| nom | NOT DONE 13 h 06 min | cp_no_curve, climb_done | none stored | 1226 C | guard 1 "heating failed", ESP zone 0, 13 h 06 min: rose 0.91 C in 5 min at 1217.6 C; true 1215 / 1223 / 1208 C |
| high | DONE 14 h 31 min, T_test 931 C (lowered by the climb detector), dwell ended at the 4 h maximum | cp_unconverged, cp_no_curve, hr_fired, dwell_done, not_soaked, relay_skipped | all three REFUSED [refused_not_soaked] | 939 C | none |
| asrun | NOT DONE 8 h 58 min | none | none stored | 909 C | guard 1, ESP zone 2, 8 h 58 min: rose 0.75 C in 5 min at 879.2 C; true 907 / 912 / 882 C |

No bracket stores a result at the cone 6 level. The same four rows with the relay skipped (dwell-only) end the same way.

### Autotune at the default level (910 C), used for the gains of the firing rows (3 zones, sensor on = off)
| Bracket | End | Run flags | Zone results (flags) | Stored gains Kp / Ti (s) per zone |
|---|---|---|---|---|
| low, relay | DONE 15 h 02 min | cp_unconverged, cp_no_curve, climb_done, dwell_done, not_soaked, relay_done | all three REFUSED [secant_k, gains_out_of_bounds, conservative, low_confidence] | none |
| low, dwell-only | DONE 14 h 37 min | ... dwell_done, not_soaked | all three REFUSED [refused_not_soaked] | none |
| nom, relay | DONE 13 h 35 min, "relay measured: four settled cycles" | cp_unconverged, cp_no_curve, climb_done, dwell_done, relay_done | bottom REFUSED and top REFUSED [secant_k, gains_out_of_bounds, conservative, low_confidence (top also two_point)], mid FULL | mid 0.0358 / 342 only |
| nom, dwell-only | DONE 13 h 03 min | cp_unconverged, cp_no_curve, climb_done, dwell_done | all three SKIPPED [tangent_l (top also two_point)] | 0.0181 / 3789, 0.0063 / 14426, 0.0194 / 3759 (**used for the nom firing**) |
| high, relay | DONE 14 h 22 min, relay not run | cp_unconverged, cp_no_curve, climb_done, dwell_done, relay_skipped | all three SKIPPED [tangent_l] | 0.0188 / 3661, 0.0063 / 15005, 0.0211 / 3382 (**used for the high firing**, it is the relay-skipped dwell result) |
| asrun | NOT DONE 7 h 46 min, T_test 806 C | cp_unconverged, cp_no_curve, hr_fired | none | none (guard 1, ESP zone 2, rose -1.01 C in 5 min at 800.3 C; true 805 / 817 / 803 C) |

### Cone 6 firing (3 zones, h10, real executor)
| Bracket | Sensor | Gains | End | Cone error | Peak sensor node / ware (C) | Trips (true sensor node then) |
|---|---|---|---|---|---|---|
| low | on, off | none in any variant | NOT RUN | | | |
| nom | on | dwell-only set of the default level autotune | finished 16 h 47 min | +0.11 / +0.16 / -0.69 | 1192 / 1193 / 1178 and ware 1192 / 1192 / 1178 | none |
| nom | off | same | finished 16 h 47 min | identical | identical | none |
| high | on | default level relay-skipped dwell result | finished 14 h 52 min (ran out of schedule short) | -5.11 / -5.18 / -6.45 | 1117 / 1121 / 1099 and ware 1117 / 1120 / 1099 | none |
| high | off | same | FAULTED, aborted 13 h 25 min | -6.68 / -6.86 / -7.97 | 1094 / 1093 / 1076 and ware 1093 / 1091 / 1075 | guard 1 "heating failed" on all three zones at 48327 s (13 h 25 min): rose 2.25 C in 15 min (needed 2.25 C); true 1093 / 1089 / 1075 C |
| asrun | on, off | none in any variant | NOT RUN | | | |

### One-zone kiln (nom and asrun; the 3-zone plant with one duty on all three elements, run on the mid thermocouple)
| Bracket | Sensor | Level | End | Result | Trip |
|---|---|---|---|---|---|
| nom | on | cone 6 | DONE 8 h 16 min, T_test 903 C, peak 924 C, flag reach_stop | REFUSED [refused_reach_stop] | none |
| nom | on | default | DONE 5 h 20 min, T_test 674 C, peak 692 C, reach_stop | REFUSED [refused_reach_stop] | none |
| nom | off | cone 6 and default | NOT DONE 1 h 16 min, peak 106 C | none | guard 3 "runaway", ESP zone 2, at 4539 s: heat commanded off 466 s, rose 11.1 C (1.48 C/min), reading 106.6 C; true 102 / 125 / 130 C |
| asrun | on | cone 6 | NOT DONE 6 h 47 min, peak 779 C | none | guard 1, ESP zone 2: rose 0.94 C in 5 min at 747.4 C; true 752 / 783 / 754 C |
| asrun | on | default | DONE 5 h 16 min, T_test 668 C, peak 691 C, reach_stop | REFUSED [refused_reach_stop] | none |
| asrun | off | cone 6 and default | NOT DONE 1 h 16 min, peak 106 C | none | the same guard 3 trip as nom, same second |

No one-zone autotune stores gains, so no one-zone firing was run (NOT RUN, stated). The candle rows were not repeated in round 5b. The round 4 candle rows are withdrawn.

### Rows not done
Candle rows (3 zones and 1 zone, all brackets); firing rows for low, asrun and both one-zone brackets (no gains exist for them, see above). The autotune per-zone peaks (sensor node and ware) are not logged for the autotune rows.

### Firmware weaknesses re-checked on these rows
- **ATBOUND (relay result over `az_res_bound` withheld, no fall-back to the valid dwell-only set; relay-period skip did not fire): REPRODUCED.** nom, default level, relay run, sensor on and off: relay done (four settled cycles), measured period Tu 118 s = 1.97 heater windows of 60 s, bottom and top REFUSED with `gains_out_of_bounds` (flags secant_k, conservative, low_confidence), only the mid zone FULL (Kp 0.0358, Ti 342 s), no `relay_window` flag. The dwell-only set of the same plant (SKIPPED, 0.0181 / 3789 and 0.0194 / 3759 for the same zones) is valid and fired cone 6 at +0.11 / +0.16 / -0.69 cone with no trip, so a fall-back would have worked. low, default, relay: Tu 138 s = 2.3 windows, all three REFUSED with `gains_out_of_bounds`, and the dwell-only set is also refused (not soaked), so there is nothing to fall back to. The skip threshold is on the PREDICTED period (under 2.4 windows); the measured 1.97 and 2.3 windows show the prediction did not catch these.
- **G4LEAD (guard 4 faults a cone 6 firing when the ramp lock holds and lead back-off starves the slow top zone): NOT REPRODUCED on nom (both sensor settings, no trip, the top zone -0.69 cone short) and CHANGED on high.** high with a sensor: the firing runs the whole schedule and finishes 5.1 to 6.5 cones short with no trip (no guard 4); high without a sensor: faulted at 13 h 25 min by guard 1 "heating failed" on all zones at a true 1093 / 1089 / 1075 C, not by guard 4. low and asrun have no gains and could not be tried; the ramp lock state was not logged, so this does not say the cause of round 4's guard 4 is gone, only that these gains and this plant do not reach it.
- **ONEZ-G3 (one zone, no current sensor, guard 3's rate path cannot cover a 15 minute tube lag): REPRODUCED.** nom and asrun, one zone, sensor off, cone 6 and default level: guard 3 at 1 h 16 min (4539 s), reading 106.6 C, heat commanded off 466 s, rose 11.1 C at 1.48 C/min; the true sensor nodes were 102 / 125 / 130 C. With the sensor on, no trip in either bracket (nom runs to 8 h 16 min).
- **One-zone autotune with a sensor ended with REACH_STOP (nom, cone 6 level: 8 h 16 min, T_test 903 C, peak 924 C; default level: 5 h 20 min at 674 C):** the stop is `azg_pinned` in the checkpoint HOLD phase (`drivers/control/autotune_engine_allzones_guard.c:118-126, 204-211`): window mean duty at least 0.95, 10 min slope under 0.05 C/min, reading more than `AZ_BAND_C` under T_cp, sustained 10 min; the message is "zone 3: element weak or dead, or at its reachable maximum" (`autotune_engine_allzones.c:1424`). At 29730 s the harness's duty columns show the engine's zone at duty 1.00 while the control zones of the plant ran at 0.60, with its reading at 903.1 C flat (about 0 C/min) against a setpoint of 918.8 C while the other two readings were 924.0 C. So the rule fired on a zone that is a full 20 C under its neighbours with the plant's heat set by another zone's duty: in this one-zone mapping on the three-zone plant the tuned zone's commanded duty is not what heats the plant. This looks like a harness mapping artefact of the one-zone variant (the tuned engine zone is not the zone that drives the elements), not a verdict on a real one-zone kiln. It was not isolated further; the firmware was not changed.

### What the rows predict for the real kiln
These are sim predictions bracketed by low / nom / high / asrun; everything above about 675 C is extrapolation.
- At the cone 6 level the wizard-settings autotune completes with gains in NO bracket: low and high end with refused results (reach stop with the budget lowered; not soaked), nom and asrun end NOT DONE by guard 1 at the climb. A kiln that behaves like any of these brackets will not store a cone 6 level result.
- At the default level (910 C) only nom and high give usable gains (nom: dwell-only because the relay result is withheld, ATBOUND; high: the relay is skipped); low gives none; asrun does not finish.
- A cone 6 firing on those gains: nom finishes cone 6 within 0.7 cone but takes 16 h 47 min; high does not reach cone 6 (5 to 6.5 cones short, with a sensor), or faults by guard 1 (without).
- One-zone kilns: without a current sensor the autotune ends by a false guard 3 trip at about 107 C; with a sensor it ends by reach stop or guard 1 (and see the harness caveat above).

## Logger fix (2026-12-24)
`kiln_run_logger.py` wrote `z{i}_amps` from CT channel i. The device maps CT channel to zone through `ct_channel_map` (zone list [2,1,3]: CT0 is mid, CT1 is top, CT2 is bottom),
so the log's per-zone amps were wrong. It now writes `z{i}_zone_amps` through the map and keeps the raw channels as `ct{i}_amps`. The existing run's CSV is not rewritten;
the fit takes the corrected currents from `final_params.json`.

## Limits
- Nothing above about 675 C was observed (the fit's data about 600 C). The brackets span the unknown; the rows do not say which one is right.
- Voltage 240 V is assumed; the firebrick data are catalogue values.
- The hold-energy total is 0.57 against the 0.7 to 1.4 target: NOT MET; the mid zone's zero hold duty is a plant artefact.
- The heat-only hold-out FAILS its limit (13.7 / 23.0 / 22.5 C RMS against 6 / 13 C).
- Round 4 does not model moisture, so the first-hour behaviour of a damp kiln is not covered.
- The 1-zone plant is the three-zone plant with one duty driving all three elements and the control zone reading the middle thermocouple.

## Limits for test authors
What a test or a study MAY conclude from this plant:
- the ORDER of the zones (which zone lags, which leads, bottom and mid against the top);
- lag-driven behaviour up to about 675 C (first responses, tube lag, the climb of the zones against each other, guard 1 / 3 timing that depends on lag);
- how sensitive a guard's timing or a rule is across the four brackets (a result that changes between low, nom, high and asrun is a sensitivity, a result that does not is robust to the unknown above 675 C).

What it MAY NOT conclude:
- the ABSOLUTE reach (which temperature the real kiln gets to, or whether it gets to cone 6): the brackets disagree by hundreds of degrees (reach 1038 to 1480 C), and none is known to be right;
- a cone accuracy claim (cone error, over- or under-fire in cones) at the level of a firing above about 675 C;
- the hold duty of the mid zone, or any hold-energy, hold-duty or cost figure (total ratio 0.57 of the wanted 0.7 to 1.4: NOT MET; mid zone zero is an artefact);
- anything that depends on ONE bracket only: a finding that holds in nom but not in low, high and asrun is a finding about that bracket's extrapolation, not about the kiln;
- the one-zone rows as a statement about a real one-zone kiln (the one-zone variant is the three-zone plant with one duty on all three elements; its REACH_STOP at 903 C looks like a harness mapping artefact, see the rows section).
