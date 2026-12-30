# ownerkiln plant, round 4 design (review hand-off)

> Record (2026-12-25): the Opus design note the `ownerkiln` plant was built from (round 4). Numbers in it predate the round 5 refit; the current values are in `final_params.json` and `docs/sim/OWNERKILN_MODEL.md`. Kept because the bracket choice ("anchored to a believable reach, not to data") is explained only here.

Reviewer: Opus, 2026-12-24/25. Host analysis only; no kiln, board or repo was touched. Package reviewed: `C:\wt\kilnmodel_j0yuqo` HEAD 328437a42 (rounds 1 to 3 on origin/dev ae1d36cbc).
Data: `logs/kiln_runs/autotune_2026-12-24/readings.csv`, copied here as `readings.csv` at elapsed 40050 s (05:07:29 UTC, 3743 rows: 5 h of heating, 6 h 07 min of cool-down to 159 / 186 / 189 C). Prototype and evidence: every `.py` in this folder (numpy only; the venv has no scipy).

## 1. Why three rounds failed (diagnosis)

1. **A large internal thermal mass is missing.** Drive a 3 in K-23 wall with the measured raw thermocouples as its hot face (`bc_slab.py`): by the heat stop the walls have taken 6.4 kWh of the 22.8 kWh delivered, and one hour into the cool-down the wall is still *absorbing* 840 W from the chamber. With the heat off, that heat must come from a store inside the chamber. Regressing (delivered - wall uptake) on dT/dt and (T - Ta) over 10 min windows (`regress.py`) gives M = 79 kJ/K from the heating and 86 kJ/K from the cool-down, plus an extra instantaneous loss of 3.8 / 3.3 W/K. The two phases agree, and the result holds across wall brackets (2.5 to 3.5 in, k x0.8 to x1.3: M 61 to 108 kJ/K). 85 kJ/K is about 85 to 95 kg of ceramic (shelves, posts, ware) or equivalent.
   Round 3 had no place for this mass. Its per-zone "hot face" capacity sits *in series* between the element node and the wall, and the brick's density and cp were capped. So the fit pushed density, cp, area, skin, floor and lid all to their "more" bounds, and the bottom zone fell apart: 237 kJ/K behind 4.1 W/K, a 16 h time constant, with its heat leaving sideways through the exchange.
2. **An extra instantaneous loss exists in this run.** At 600 C the fitted plant loses 4.1 kW at steady state: 1.8 kW through the brick walls, 1.5 kW through a linear (infiltration-like) path and 0.9 kW through a radiative (T^4) path at the top. Radiation fits the top better than a linear law (RMS 2.85 against 3.42 C). The fitted values are 2.56 W/K (about 2.5 g/s of air) and 0.028 m2 of effective radiating opening, which is about a lid propped 1 to 1.5 cm or an open vent. This loss has no storage behind it, which is why a more conductive wall cannot replace it: all three wall-bracket refits keep 2.2 to 2.9 W/K and 0.022 to 0.033 m2. This single term decides the extrapolation (section 4).
3. **The log's `z*_amps` columns are CT channel indices, not zones.** `tools/PcTools/src/kilnctrl/kiln_run_logger.py:288-306` writes `ct_current_a[i]` into `z{i}_amps`. The snapshot's `ct_channel_map` maps CT0 to Mid and CT1 to Top. Checked by running: `z0_relay_on` (Top) agrees with `z1_amps > 5 A` in 97.9 % of polls but with `z0_amps` in only 61.9 %; Mid is the mirror image (97.8 % against 61.5 %). The correct currents are bottom 14.68 A (`z2_amps`), mid 14.34 A (`z0_amps`) and top 13.38 A (`z1_amps`). Round 3 swapped mid and top, giving mid 7 % too little power and top 7 % too much.
4. **The top thermocouple reads 2.45 C low.** At the isothermal start (13 idle rows) the readings are bottom 8.56, mid 8.56, top 6.10 C. The top zone is configured with `cal_offset_c = -2.2222`, which is -4 F entered as a Celsius offset; that may be the cause, but this is not verified. Round 3 ignored the offset. At the 118 C hold, 2.45 C moves 50 to 80 W between zones.
5. **Heat rises by convection.** In the hold the top runs hottest on 210 W and the mid holds on 120 W while the bottom supplies 536 W. Symmetric exchange cannot heat the hottest zone from a colder one, so round 3's mid-top exchange ran to its 60 W/K bound trying. A power-proportional upward share that falls with temperature (the convective share of element heat) fits all three zones.
6. **The thermocouple lag is large and depends on temperature.** The data want a two-stage tube at about 3 times the stock tube capacity: about 15 min at 100 C and 2.5 min at 600 C (the firmware compensates 60 s). This lag cannot be separated from the coupling time of the internal mass (correlation -1.0), so treat it as an effective lag. Round 3's wire diameters at both extremes were this mismatch.
7. **The fit machinery made it worse.** 25 parameters, a finite-difference LM run through the C plant at 10 to 25 min per fit, and random starts spread from 6.1 to 17.2 C. Fitting in Python (0.4 s per replay) is about 50 times faster and puts the physics in one place.

Code read and no arithmetic bug found: the slab half cells, the series skin, the explicit sub-step stability, the relay reconstruction (reused here unchanged), and the use of raw channels (no lag-compensated column leaks in: `RAW` map in `fit_ownerkiln.py`). The coarse 4-node slab with an 8.6 mm hot-face half cell is a structural weakness, not a bug.

## 2. Model structure (prototype: `model.py`, `tube.py`, `props.py`)

Zones z = 0 bottom, 1 mid, 2 top. Nodes per zone:
- **H_z**, the hot face / chamber node. It receives the heater power and drives the thermocouple. Capacity c_H = 1500 J/K (elements plus air; the first brick cell is a separate node).
- **M_z**, the internal mass (furniture or load). Capacity M x share_z x cp_f(T) / cp_f(600). Coupled to H_z by G_M = A_M (5 + 4 x 0.85 sigma T_m^3), with A_M = 0.06 m2 per kJ/K of M_z (5/8 in cordierite shelves).
- **Side wall slab**: 8 nodes, geometric cell widths with ratio 5 from inner to outer cell (inner cell 3.7 mm for 3 in), radial (cylindrical) areas and volumes; inner radius 0.292 m, zone height 0.2457 m. Face link: k(T) A_edge / (w0 / 2), straight to H_z.
- **Floor slab** (bottom zone) and **lid slab** (top zone): planar, 0.268 m2, 8 nodes, same brick. Face coupled to H_z through a radiative gap g = A (5 + 4 x 0.8 sigma T_m^3) in series with the half cell. The floor's k is multiplied by 0.5 (stand plus board, a prior); the lid's by 1.0.
- **Outer boundary of every slab**: half cell in series with h_out(Ts) = 1.42 ((Ts - Ta) / 0.74)^0.25 x hmul + 0.6 sigma (Ts^4 - Ta^4) / (Ts - Ta), with hmul 1.0 for the side walls, 0.6 for the floor underside and 1.3 for the lid top. Ta = 8.5 C.
- **Exchange** between H_z and H_z+1: G_x = 0.268 (hx + Fx x 4 sigma T_m^3).
- **Plume**: a share beta(T_z) = beta0 x 8 / (8 + 4 x 0.8 sigma T_z^3) of zone z's heater power is delivered to zone z+1. The top zone keeps its own share.
- **Infiltration**: G_inf (W/K) on the bottom. The advective chain (in at the bottom, out at the top) and a plain bottom g_ea fit the same (RMS 2.54 against 2.48), so use g_ea on zone 0.
- **Top radiative opening**: A_r sigma (T_2^4 - Ta^4) from H_2.
- **Extrapolation knob above 600 C**: for both extra-loss terms, loss(T) = loss(600) + xgrow x (law(T) - law(600)). Brick k growth above 600 C is scaled by `hi` (the round-3 knob).
- **Thermocouple**: the existing SIM_TUBE_TWO_STAGE (OD 13 mm, wall 2 mm, eps 0.7, h_conv 6, wire 3.26 mm, wire eps 0.6), with tube_rho fitted. Reading = bead - offset_z, offsets (0, 0, 2.45) C.
- **Heater**: P_z = f_on,z x I_z(T) x 240 V, with I(T) fitted on the corrected CT channels: bottom 15.217 - 0.00126 T, mid 14.952 - 0.00144 T, top 13.850 - 0.00106 T (A, T = the zone's raw reading). f_on comes from round 3's `reconstruct_relay` (unchanged).

### Fixed priors
| item | value | source / bracket |
|---|---|---|
| chamber | D 0.584 m, H 0.737 m, three equal zones; side 0.4508 m2 per zone, floor and lid 0.2679 m2 | owner's dimensions |
| wall thickness L | 0.0762 m (3 in), floor and lid the same | prior; refit at 2.5 in (`v_L25.txt`) |
| brick k(T), W/mK at mean T | 0:0.110 200:0.120 400:0.135 600:0.150 800:0.165 1000:0.185 1200:0.205 1400:0.225 (linear) | K-23 / JM-23 class published range (0.12 to 0.20 W/mK over 260 to 1100 C); +-25 %, refits at x0.8 and x1.25 |
| brick cp(T), J/kgK | 0:820 200:930 400:1000 600:1050 800:1090 1000:1120 1400:1160 | aluminosilicate refractory |
| brick rho | 500 kg/m3 | K-23 class 0.48 to 0.53 g/cm3 |
| furniture cp_f(T) | 0:750 200:900 400:1000 600:1060 800:1100 1000:1130 1400:1170 | cordierite |
| floor_k, lid_k | 0.5, 1.0 | prior; free fits ran to 0.3 and 4 with strong correlations (-0.96, -0.97) against the leak terms, so they are pinned |
| jacket eps | 0.6 | painted or oxidised steel |
| wire diameter | 3.26 mm (8 AWG) | freed, it runs to 6 mm against tube_rho (no information) |
| A_M per kJ/K | 0.06 m2 | 5/8 in cordierite; freed, its correlation with tube_rho is -1.0 |
| voltage | 240 V | nameplate 3600 W per zone with 15.2 A cold is consistent with 240 V; +-4 % |

### Fitted parameters (8; `final_params.json`; none on a bound)
| name | value | bounds | meaning |
|---|---|---|---|
| M | 84.6 kJ/K (at 600 C) | 1 to 300 | internal mass; wall refits give 83 to 87 |
| msb | 0.373 | 0.05 to 0.9 | bottom share of M (mid and top 0.313 each) |
| hx | 24.3 W/m2K | 0 to 80 | convective exchange on 0.268 m2 (6.5 W/K) |
| Fx | 0.215 | 0 to 3 | radiative exchange factor (8.7 W/K at 600 C) |
| beta0 | 0.300 | 0 to 1 | plume share: beta 0.13 at 118 C, 0.02 at 600 C |
| G_inf | 2.56 W/K | 0 to 10 | bottom infiltration / extra loss |
| A_r | 0.0280 m2 | 0 to 0.05 | top radiative opening |
| tube_rho | 8675 | 500 to 30000 | tube capacity, 3.1 x stock; lag about 15 min at 100 C, 2.5 min at 600 C |

## 3. Evidence (all numbers from runs in this folder)

Delivered energy (relay reconstruction x corrected-CT current x 240 V; `power.py`): total 22.88 kWh (bottom 9.93, mid 5.84, top 7.11). By hour 0 to 4: 1.78, 1.67, 2.32, 8.24, 8.85 kWh. The hold (log elapsed 5941 to 9541 s) means are 536 / 120 / 210 W. An amps-sample estimate is 10 to 15 % higher in hours 0 to 2: the CT reading outlasts relay-off on short pulses, so the relay basis is kept.

| zone | heating RMS / worst | cool-down RMS / worst | heating-only fit, cool-down predicted | late-climb hold-out (t >= 12000 s) | hold ratio, closed loop 60 min (120 min) |
|---|---|---|---|---|---|
| bottom | 3.9 / 8.9 | 1.4 / 6.5 | 4.7 / 11.5 | 5.5 / 8.8 | 0.78 (0.83) |
| mid | 3.4 / 6.2 | 1.6 / 4.7 | 2.0 / 6.3 | 7.5 / 11.4 | 0.00 (0.00) |
| top | 3.9 / 9.0 | 2.4 / 6.7 | 4.7 / 11.5 | 9.7 / 15.2 | 0.42 (0.63) |

Round 3 for comparison: 4.8 / 7.6 / 8.6 heating; 24 / 47 / 42 predicted cool-down; late climb 4.3 / 18.6 / 22.1. Targets met: heating and cool-down RMS <= 5 with worst < 12; cool-down predicted within 15; 0 of 8 parameters on a bound.
- **Hold ratio: not met.** The total ratio is 0.59 (0.67 at 120 min). The model's mid needs no heat of its own: it sits 1 to 3 C above setpoint on the bottom zone's plume (beta = 0.13 at 118 C, about 70 W) plus exchange. The real mid needed 120 W. Mid's own need is a small difference of large flows, so a 1 C thermocouple difference changes it completely; the total is the meaningful number.
- **Hold drift (data minus model)** is +6.6 / +6.4 / +3.9 C over the hold. The real kiln took about 250 to 300 W more at 118 C than any variant. Water in the brick (it ran to its 3 % bound, RMS 2.85 to 2.70) and a slower internal mass did not remove it. The likeliest causes are moisture in the load (greenware or wet shelves) or a slow mass with internal conduction.
- **Late-climb hold-out**: top 9.7 C RMS with a +9 C bias. Without the climb the fit under-estimates the top loss growth, which is the same unidentifiability as section 4.
- **Heat stop (replay)**: hot face 582 / 597 / 594 C, internal mass 577 / 592 / 590 C, skin side 62 / 64 / 64, lid 61, floor 34 C (round 3: 11 / 32 / 39).
- **Wall refits** (k x0.8, x1.25; L 2.5 in): RMS 3.03 / 2.75 / 2.80, M 86 / 83 / 87 kJ/K, G_inf 2.86 / 2.22 / 2.33, A_r 0.033 / 0.022 / 0.025. The wall properties cannot be separated from the extra loss. M and the extra loss are robust.

### Extrapolation (`validate.py`; the run never exceeded 598 C)
The steady loss of the fitted plant is 0.57 kW at 118 C and 4.1 kW at 600 C. With the extra-loss laws as fitted (as-run) it is 15.3 kW at 1222 C (radiative top 7.9 kW) against 9.5 kW of heater power at 1222 C, so **the as-run kiln could not reach cone 6** (full-power reach 977 to 1036 C). The 100 to 600 C data cannot tell whether that extra loss keeps its law above 600 C, or whether it was specific to this run (lid propped, plugs out, vent). The brackets therefore scale the growth above 600 C (xgrow) and are chosen to span the believable reach of a 10.8 kW, 197 L cone 8 to 10 kiln:

| bracket | xgrow / hi | reach bottom / mid / top C | 1000 to 1100 C, full power C/min | 1100 to 1200 C/min | full power 1000 to 1222 C | skin side / lid after 30 h |
|---|---|---|---|---|---|---|
| low loss | 0.10 / 0.85 | 1461 / 1465 / 1445 | 1.52 / 1.52 / 1.43 | 1.18 / 1.16 / 1.10 | 2.9 / 2.9 / 3.1 h | 197 / 195 C |
| nominal | 0.18 / 1.0 | 1351 / 1356 / 1328 | 1.33 / 1.32 / 1.20 | 0.90 / 0.92 / 0.79 | 3.7 / 3.6 / 4.2 h | 187 / 183 C |
| high loss | 0.30 / 1.2 | 1252 / 1257 / 1222 | 1.04 / 1.04 / 0.88 | 0.51 / 0.53 / 0.32 | 6.5 / 6.2 h / top never | 176 / 171 C |
| as-run (diagnostic) | 1.0 / 1.0 | 1024 / 1036 / 977 | none | none | never | 146 / 138 C |

Cone 6 segment from 1000 to 1222 C: a 100 C/h segment needs 2.22 h and a 150 C/h segment 1.48 h, and the plant cannot keep up with either in any bracket. At full power the segment takes 2.9 to 3.1 h (low), 3.6 to 4.2 h (nominal) and 6.2 to 6.5 h (high, the top never arrives). On a ramp with bottom and mid held to setpoint, the top stalls about 7 C short (1214.5 C in the low bracket): the top is the limiting zone.

## 4. Implementation hand-off (Sonnet builder)

### C plant (worktree `firmware/KilnFW/App/test/sim_plant.c|h`, `sim_kiln_presets.c|h`, `sim_ownerkiln.c`)
Every new field must default to 0 and be read only when set, so every other plant stays bit-identical. The slab code is already ownerkiln-only (`slab_dx_m > 0`), so it can change freely.
- **Keep** the slab machinery and change it:
  - 8 nodes (SIM_SLAB_N 8) with per-node widths w[] and edge areas a_edge[] / volumes in cfg arrays (cylindrical side, planar caps).
  - Up to 2 slabs per zone (side plus floor or lid), each with its own k multiplier, outer hmul and face mode (direct half cell, or radiative gap in series).
  - The k and cp tables from section 2; delete `slab_cp_factor` and the old 4-point k law.
  - The outer h_out(Ts) law instead of the fitted `skin_h`.
  - **Attach the slabs to the element node E**, not to L.
  - Integrate each slab implicitly (Thomas tridiagonal, backward Euler) with E held over the step. Explicit at 30 s is no longer stable with 3.7 mm cells.
- **Remap the three-node zone**:
  - E = H. c_e = 1500 J/K; `sensor_bias_p` = 1 so the sensor sees E.
  - L = M_z, with c_l = M x share and a cp_f(T) factor (new field `load_cp_curve`, default off).
  - g_el(T) = A_M (5 + 4 x 0.85 sigma T_m^3): new field `g_el_rad_area_m2`, added to `g_el_w_per_c` when > 0.
  - g_la = 0.
- **Reuse existing fields**: `g_ea_w_per_c` on zone 0 = G_inf (with the xgrow form above 600 C, new tiny branch); `radiative_coeff_w_per_k4` on zone 2 = A_r x sigma (xgrow form above 600 C, new branch); `exchange_w_per_c` = hx x 0.268; SIM_TUBE_TWO_STAGE with `tube_rho_kg_m3` = 8675 and `tube_wire_d_mm` = 3.26.
- **Add**:
  - `exchange_rad_m2` (= Fx x 0.268) giving a 4 sigma T_m^3 term in the exchange.
  - `plume_beta0` in `sim_kiln_cfg_t`, which moves beta(T_E,z) x u_z x P_z from zone z to z+1 in `sim_kiln_thermal_step`.
  - A per-zone reading offset (`sensor_offset_c`; top -2.45) applied in `sim_kiln_reading_c`, or in the replay harness only.
- **Remove**: water (`slab_water_frac`, `slab_hwm_c`, KILN_OWNERKILN_DRY), the 5 % lid term (`lid_rad_w_per_k4`, LIDLOSS), `area_mult`, `floor_mult` / `lid_mult` as fitted, `bias[]`, `wire_d_mm[]` per zone, `transport_s`, `heater_delay_s`, c_tot / elem_share. Keep `duty_follow_zone0` and the REAL guard switch.
- **Knobs**: `KILN_OWNERKILN_XGROW` (default 0.18) and `KILN_OWNERKILN_HILOSS` (default 1.0). Brackets: low 0.10 / 0.85, nominal 0.18 / 1.0, high 0.30 / 1.2, as-run 1.0 / 1.0.
- **Stiffness**: at 1222 C, G_M is about 1.1 kW/K against c_e 1500 J/K (tau about 1.4 s). Include G_M, the cap gaps and the exchange radiation in `tau_min`. The existing 64-sub-step cap is enough.
- `sim_kiln_linearise*` and `sim_plant_three_node_step` stay invalid for this plant. Update `gt_wall_steady` for the new attach point, or mark it invalid.

### Fitting procedure (Python, not C)
Port this folder into `docs/sim/data/ownerkiln/` as a module: `load.py`, `power.py`, `data30.py`, `props.py`, `tube.py`, `model.py`, `fit.py`, `run3.py`, `holdout.py`, `validate.py`, `steady.py`. The fit never calls the C plant.
1. **Data.** Copy `readings.csv`. Rebuild f_on with `reconstruct_relay` (round 3, unchanged). Take each zone's current from the CT channel given by `snapshot_start.json` `ct_channel_map` (Mid CT0 = `z0_amps`, Top CT1 = `z1_amps`, Bottom CT2 = `z2_amps`) and fit a linear I(T) on samples above 10 A. Bin to 30 s. Targets are the raw channels (`ch1_temp_c`, `safety_tc_c`, `ch2_temp_c`). Per-zone offsets are the mean of the idle rows before the run, relative to bottom and mid.
2. **Priors.** Fix the section 2 table.
3. **Fit.** Bounded LM in transformed space (log for M and tube_rho), forward differences with step 1e-3, a process pool for the Jacobian, 30 iterations. Start from `final_params.json` plus 6 log-uniform random starts and keep the best. A cool-down-only pre-fit (M, msb, G_inf, A_r, hx, Fx) is a good first stage.
4. **Hold-outs** (same code; the mask argument of `run3.py`): `heat` (predict the cool-down) and `noclimb` (predict heating at t >= 12000 s). Wall refits: kscale 0.8 and 1.25, L 0.0635.
5. **Brackets.** Pick xgrow so the 30 h full-power reach (minimum zone) is 1430 to 1470 (low), 1310 to 1370 (nominal) and 1200 to 1260 (high).
6. **Export** to `sim_ownerkiln_values.inc`. The C replay must reproduce the Python replay within 1.0 C per bin per zone. This is the new equivalence gate; the Python replay csv is committed with the values.

### Validation gates (fixed absolute limits; never regenerated)
| gate | limit | this prototype |
|---|---|---|
| heating RMS / worst per zone | <= 4.5 / <= 10 C | 3.9 / 3.4 / 3.9; 8.9 / 6.2 / 9.0 |
| cool-down RMS / worst | <= 3.0 / <= 8 C | 1.4 / 1.6 / 2.4; 6.5 / 4.7 / 6.7 |
| heating-only fit predicting the cool-down RMS / worst | <= 6 / <= 13 C | 4.7 / 2.0 / 4.7; 11.5 / 6.3 / 11.5 |
| late-climb hold-out RMS / worst | <= 10 / <= 16 C | 5.5 / 7.5 / 9.7; 8.8 / 11.4 / 15.2 |
| parameters on a bound | 0 | 0 |
| M, G_inf, A_r | 40 to 150 kJ/K, <= 4 W/K, <= 0.05 m2 | 84.6, 2.56, 0.028 |
| nominal reach, minimum zone | 1250 to 1450 C | 1328 |
| skin at the heat stop, side | 40 to 120 C | 62 to 64 |
| nominal full-power climb, 1000 to 1100 C | >= 0.5 C/min | 1.20 |
| C replay against Python | <= 1.0 C per bin | to build |
| hold ratio | report only (known: total 0.59) | 0.78 / 0.00 / 0.42 |
| other plants | bit-identical (`check_e3q_shift_bounds.ps1 -Base origin/dev`, existing exact-value tests) | |

Negative-test the new gates with `tools/negtest.ps1`: M x0.7, G_inf x0 and A_r x0 must be caught (round 3's floor-multiplier mutation was missed).

## 5. The round 3 standard rows: plausible or artefacts?
- **T_test lowered to 910 C** is plausible in direction for this kiln as loaded and vented: at 1100 to 1200 C the nominal bracket climbs 0.8 to 0.9 C/min and the top cannot hold 1222 C while mid is held. The 910 C value is not trustworthy, because round 3's plant reached 1528 to 1708 C (too strong) and its bottom zone was degenerate.
- **REFUSED, "zones did not settle within 4 h"**: mostly an artefact. The degenerate bottom lump (237 kJ/K behind 4.1 W/K, tau 16 h) cannot settle. In this design the slowest chamber mode is the wall (a few hours), so a settle failure at 910 C would come only from the duty still drifting, not from the temperature.
- **Guard 4 trips with nominal gains** near cone 6: artefacts on round 3's nominal plant, which had too much reach and a lagging degenerate bottom. A top-zone guard 4 at cone 6 *is* plausible for the real kiln in the high-loss bracket or the as-run state.
- **The one-zone rows' -5 to -6.5 cone bottom error**: an artefact of the degenerate bottom zone. At full power the zones of this design sit within about 10 to 30 C of each other.

## 6. Open uncertainties and what would settle them
1. **Was this run sealed?** The extra loss (2.56 W/K at the bottom and 0.028 m2 radiating at the top: 2.4 kW at 600 C) looks like a propped lid, peephole plugs out or a running vent. Whether it exists in a normal firing decides cone 6 feasibility (as-run: no).
2. **What was in the kiln?** M = 85 kJ/K needs about 90 kg of ceramic. An empty kiln would make this a different plant. Load is a per-firing input.
3. **Above 600 C** nothing is measured. The brackets are anchored to a believable reach, not to data. One sealed firing to cone 6 with the same logging, a cool-down to below 100 C, the line voltage under load and one jacket temperature at the stop would replace the brackets with a fit.

Smaller items: the hold drift (+6 C/h, about 250 W unexplained); the thermocouple lag against the internal-mass coupling (cannot be separated: a step test at about 300 C with logging every second would split them); voltage +-4 %; the top offset's origin (the -4 F calibration entry); the low-duty energy (+-10 % in hours 0 to 2).
