# ownerkiln: the owner's real kiln as a named sim plant (2026-12-24 run, round 4)

Host simulation only. No board or kiln was touched. Every input is the logged run `logs/kiln_runs/autotune_2026-12-24/` (read-only, copied once per fit).
Plant name: `ownerkiln` (nominal bracket), `ownerkiln_low`, `ownerkiln_nom`, `ownerkiln_high`, `ownerkiln_asrun` (`sim_kiln_preset_by_name`); in the harnesses it is variant 3
(`RX_VARIANT=3`, `KILN_OWNERREAL_VARIANTS=3`). Zone order in the sim: 0 bottom, 1 middle (J7), 2 top (log z2 / z1 / z0).

**Read this first.** The run only reached about 600 C and then cooled for 6 h 07 min. Everything above that is extrapolated, and the run cannot decide how fast the
real kiln loses heat above 600 C. So the plant comes in four brackets. Rows run on the brackets are predictions with a range, not a measurement.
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

Outer skin at the heat stop: side 63 / 64 / 64 C, floor 34 C, lid 61 C (limit 40 to 120 C). Holdout checks (`fit/check_holdouts.py`, now computed by refitting from the current values, see its header): a fit without the last climb (t >= 12000 s) predicts that climb within 4.5 / 5.8 / 9.3 C RMS (limit 10), none of its values on a bound. **A fit on the heating only, started from the final values, predicts the cool-down badly: 13.7 / 23.0 / 22.5 C RMS, worst 15.6 / 28.4 / 29.4 C (limit 6 / 13): the hold-out limit is NOT met.** Round 4 reported 4.7 / 2.0 / 4.7 from a stored set with the radiative exchange on its bound (0); that set was not computed from the fit and the check no longer uses it. The honest result means the cool-down is not determined by the heating alone (it moves the zone exchange `hx` to 6.9 and the radiative factor to 0.04); no gate runs this check. A 30 s step differs from a 1 s step by at most 1.8 C.

### Hold energy (reported, not tuned to pass)
The 118 C closed-loop hold in the plant is checked against what the elements delivered in the log (total, with the per-zone ratio): delivered fraction in the log 0.139 / 0.028 / 0.070,
in the closed-loop plant 0.105 / 0.000 / 0.030 (bottom / mid / top; ratios 0.75 / 0.00 / 0.42). **The total ratio is 0.57 (round 4: 0.62; still inside the pin). The brief's range 0.7 to 1.4 is NOT met**;
the Python prototype gave 0.59. The gate pins 0.50 to 0.70 so a change is caught. The mid zone gets no heat at all in the plant's hold; the cause was not isolated.

## Replay gate `sim_ownerkiln`
The C plant is driven with the logged heat (rebuilt from the relay states, 30 s bins) and must match the committed Python replay `ownerkiln_replay.csv` within 1.0 C at every bin
on all three channels (actual max 0.138 / 0.048 / 0.068 C), and meet the fixed absolute limits above (`sim_ownerkiln_abs.inc`). It also checks the brackets' reach against
Python (3 C), the parameter bounds and the step size. The 8 fitted values come from `fit/refit.py`; one command refits them (README in `fit/`, numpy only, PcTools venv Python).

## Standard rows (real firmware, wizard settings, host sim)
rows below predate the round 5 refit; being re-run

Rows: all-zones autotune to cone 6 from cold, a cone 6 firing, the same two on one zone, and a 120 C candle hold (1 h) then cone 04. Full text: `rows_summary.txt`, script `ownerkiln_rows.py`.
Durations in h and min. "cone err" is the cone error per zone bottom / mid / top (negative = short).

| Bracket | Autotune 3 zones | Firing 3 zones (cone 6) | Firing 1 zone | Candle 3 zones | Candle 1 zone | Autotune 1 zone |
|---|---|---|---|---|---|---|
| low | done 14 h 50 min, T_test 910 C, kind REFUSED, no gains | finished 10 h 38 min, -0.34 / +0.26 / -0.66 | finished 10 h 06 min, -0.85 | finished 11 h 04 min, -0.04 / +0.15 / -0.04 | finished 10 h 34 min, -0.83 | not done at 1 h 23 min, false G3 |
| nom | done 14 h 41 min, T_test 910 C, REFUSED | FAULTED 10 h 33 min, guard 4 all zones, -3.11 / -2.59 / -3.70, peak 1159 / 1168 / 1148 C | finished 10 h 33 min, -0.77 | finished 11 h 16 min, +0.05 / +0.27 / -0.16 | finished 10 h 38 min, -0.80 | not done, false G3 |
| high | 16 h 00 min whole-run limit, flagged dwell result, REFUSED | FAULTED 9 h 52 min, guard 4, -7.08 / -6.38 / -8.05 | finished 12 h 41 min, +0.56 | FAULTED 11 h 47 min, guard 4, -0.49 / -0.21 / -0.86 | finished 10 h 47 min, -0.71 | not done, false G3 |
| asrun | NOT DONE 8 h 46 min, T_test 802 C, guard 1 (heating failed) | finished 14 h 29 min, -20.33 / -19.49 / -22.99, peak 940 / 959 / 911 C | FAULTED 11 h 00 min, guard 1, -14.03 | finished 17 h 41 min, -5.09 / -4.63 / -6.47 | FAULTED 12 h 53 min, guard 1, -1.85 | not done, false G3 |

Autotune result flags (3 zones, low and nom): 0x4010E (CP_UNCONVERGED, CP_NO_CURVE, CLIMB_DONE, DWELL_DONE, RELAY_DONE), reason "relay measured: four settled cycles"; all three zone
results are kind 4 REFUSED (by design, no gains stored); the nom top zone also carries RELAY_SHORT. The 3-zone firing rows use the labelled nominal owner_real gains, since no
autotune stored any. Peak true temperature on finished cone 6 rows: low 1211 / 1216 / 1205 C, one zone 1202 to 1204 C.

### What the rows predict for the real kiln
- Low bracket (tight kiln): everything works. Cone 6 within 0.7 cone on all zones, about 10 h 40 min; the candle schedule lands close (11 h 04 min).
- Nominal bracket: a one-zone kiln gets to cone 6 (10 h 33 min, 0.8 cone short). A three-zone firing on the nominal gains is stopped by guard 4 (drift) at 10 h 33 min about 3 cones short. The firmware gives up on a kiln that cannot follow the ramp.
- High bracket: the three-zone firing stops at 9 h 52 min, 7 to 8 cones short. The candle run also stops. Autotune hits the 16 h whole-run limit.
- Asrun (worst case): the kiln cannot reach cone 6 (peak 940 to 1005 C) and the firmware faults or finishes far short.
- Autotune from cold on wizard settings never stores gains in any bracket (kind 4 REFUSED, or not done); that is by design (it refuses when the relay test is blocked) but means the owner would still need a stored result before a gained firing.
- One-zone autotune: in all four brackets it stops at 1 h 23 min with a false G3 runaway trip at about 120 C (heat off 452 s, rose 10.5 C). Sim prediction of a tube-lag false trip, see `docs/KNOWN_ISSUES.md` (ONEZ-G3).

## Logger fix (2026-12-24)
`kiln_run_logger.py` wrote `z{i}_amps` from CT channel i. The device maps CT channel to zone through `ct_channel_map` (zone list [2,1,3]: CT0 is mid, CT1 is top, CT2 is bottom),
so the log's per-zone amps were wrong. It now writes `z{i}_zone_amps` through the map and keeps the raw channels as `ct{i}_amps`. The existing run's CSV is not rewritten;
the fit takes the corrected currents from `final_params.json`.

## Limits
- Nothing above about 600 C was observed. The brackets span the unknown; the rows do not say which one is right.
- Voltage 240 V is assumed; the firebrick data are catalogue values.
- The hold-energy total is 0.57 against the 0.7 to 1.4 target.
- Round 4 does not model moisture, so the first-hour behaviour of a damp kiln is not covered.
- The 1-zone plant is the three-zone plant with one duty driving all three elements and the control zone reading the middle thermocouple.
