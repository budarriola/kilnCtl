# LOWHOLD-MINON study: minimum on-time at low holds (2026-12-25)

Measurement only. No firmware source change. Host simulation only, no kiln or bench; every number is simulated and none is kiln-verified. Source: `origin/dev` 709c9eabe plus a scratch patch of `heater_output.c` / `heater_output.h` (text in `docs/sim/data/lowhold_minon/heater_output_lhm_scratch.patch.txt`, applied only in the study worktree and reverted before the commit). Commit contents: this document, the data under `docs/sim/data/lowhold_minon/`, the driver `firmware/KilnFW/App/test/sim_lowhold_minon.c` and its build script `build_sim_lowhold_minon.ps1`, the ROADMAP row.

Why: the LOWDUTY study (`docs/sim/LOWDUTY_STUDY.md`, Decision and Follow-ups) found that at a 90 C hold the duty is so small that the 10 s minimum on-time dominates (one 10 s pulse moves a bare thermocouple 6 to 9 C) and that an "exact" rendering holds 91.3 C instead of 104.7 C on the small kiln. This study measures how the hold, the cone and the relay wear depend on the minimum on-time.

Owner rule respected: nothing here proposes changing the heater window or the minimum on-time of a configured kiln. The recommendation concerns defaults written for NEW setups only.

## Method

Switch. The scratch patch adds `KILN_LHM_MINON_MS` (read once with `getenv`): N ms replaces the effective minimum on-time and the running "hold until 10 s on" rule; `0` is the exact rendering (duty x window rounded down to the 1 s tick, the remainder carried to the next window, no minimum, no minimum off-time); unset is production (verified below). Window 60 s and minimum off-time 2 s throughout. "10 s, 5 s, 2 s, 1 s, none" below are 10000, 5000, 2000, 1000 and 0.

Driver. `sim_lowhold_minon.c` runs the closed loop of `sim_firing_eval` (the real `pid.c`, `heater_output.c`, feedforward, ramp assist with the firmware default on, staggered windows by rank / n, 0.5 s relay lag, 1 s tick, quantised MAX31856 reading) on one plant, one profile, one minimum on-time per process. Regenerate with `firmware/KilnFW/App/test/build_sim_lowhold_minon.ps1` (after applying the patch text to the two heater_output files), then `python docs/sim/data/lowhold_minon/run_matrix.py <exe> <outdir>` and `python docs/sim/data/lowhold_minon/make_tables.py <dir>`. `KILN_LHM_AMB=<dC>` shifts the start ambient: three replicates (0, +0.5, -0.5 C) were run and the tables average them; they differ only by window phases and noise.

Plants (all built by the existing presets): `small20` = `size_20min_1z` (the small fast kiln); `size1h1z` = the size generator at 1 h, one zone; `one_x1`, `one_x2` = the large one-zone owner kiln of `ONEZONE_STUDY.md` (whole kiln as one zone, tube thermocouple, mass x1 and x2); `size90min3z` = the 90 minute standard three-zone preset (bias 0.83); `own_bare`, `own_tube` = the owner stock three-zone plant with a bare and with a tube thermocouple; `ownerkiln` = the fitted `ownerkiln` plant, nominal bracket, three zones (`OWNERKILN_MODEL.md`).

Gains. Plants other than `ownerkiln`: SIMC gains on the exact linearisation of the plant at the hold level, exact feedforward, range rule as the earlier "ORACLE" arm (`sim_autotune_ab.c orc_build / zones_oracle`, shape copied). This isolates the rendering from tuning error but is more favourable than a stored real tune. `ownerkiln` (the ok4 plant) does not support the linearisation, so it runs on the bootstrap PI with adaptation and no feedforward model (what an unaided first firing runs). Its rows are therefore not comparable to the others; read them as one more data point on how a loop without a model reacts.

Hold run. Ramp from ambient at 60 or 150 C/h to the level, hold 7200 s. Statistics are taken over every second the commanded setpoint is at the level (the arrival gate can lengthen that a little, 7200 to 7500 s). Reading = the quantised thermocouple value the controller sees. Element = the plant's element node (the heated mass; not the ware, and for a tube thermocouple much hotter than the reading during a pulse). Entry overshoot = highest reading minus the level in the first 1200 s of the hold. Steady = last 3600 s.

Firing run. Cone 04 bisque: 150 C/h to 600, 300 C/h to 950, 120 C/h to 1062.8, 10 min hold. `cone04c` = the same after a 90 C candling hold of 2 h at 60 C/h. Cone 6: 150 C/h to 600, 300 C/h to 1100, 120 C/h to 1222.2, 10 min hold. Cone offset = the equivalent-cone score of the true sensor node (heatwork estimator, scale copied from `sim_tube_study.c cone_offset`), mean over zones. The offsets are not zero even at 10 s (the profile is not designed to land on the cone); only DIFFERENCES between settings carry meaning. Effects under 0.5 C or 0.02 cone are noise.

Honesty about the harness. This is the mirror loop (`sim_firing_eval`), not the real executor, except question 4, which uses the real executor (`sim_realexec`). The hold rows have no dwell-entry logic of the real executor, so the entry overshoot is a loop number, not a prediction of the real kiln.

Default unchanged. With the patch applied and the variable unset, `sim_realexec` prints byte-identical output to `KILN_LHM_MINON_MS=10000` and passes all its pins (`data/lowhold_minon/q4/rx_unset.txt`: "selfcheck: all passed (0 failed)"). The committed tree touches no existing file except ROADMAP.md, so every existing harness output is unchanged by construction.

## Q1. Hold accuracy against minimum on-time

Steady hold duty per plant (`data/lowhold_minon/hold_duty.csv`, exact steady state): 0.025 at 90 C, 0.036 at 120 C, 0.066 at 200 C on the small, 1 h and 90 minute kilns (0.024 to 0.028, 0.033 to 0.040, 0.059 to 0.070 on the owner stock plant); about 1.5 s, 2.2 s and 3.9 s of on-time per 60 s window. The `ownerkiln` bottom zone needs 0.082, 0.111, 0.185 (the plant has a relay-limited coupled middle zone, 0.01 is the solver's floor there). So at 90 and 120 C every kiln but the `ownerkiln` bottom zone asks for far less than the 10 s minimum (duty 0.167), and the 200 C control is still below it.

Compact table (rate 60 C/h, mean of three replicates). Each cell: reading peak above the level / level above the reading trough / mean minus level, in C, over the whole hold.

| plant | level | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|---|
| small20 | 90 C | +14.0 / -16.2 / -1.1 | +9.4 / -9.9 / +0.1 | +4.7 / -5.4 / -0.2 | +2.9 / -4.1 / -0.1 | +1.1 / -2.2 / +0.0 |
| small20 | 120 C | +17.7 / -17.2 / -0.6 | +9.6 / -11.6 / -0.3 | +4.9 / -6.5 / -0.1 | +1.7 / -2.3 / -0.1 | +1.4 / -2.7 / +0.0 |
| small20 | 200 C | +15.5 / -19.2 / -0.4 | +10.9 / -11.7 / +0.0 | +2.2 / -3.2 / +0.1 | +2.2 / -4.3 / +0.1 | +1.7 / -3.0 / +0.0 |
| size1h1z | 90 C | +8.9 / -8.1 / -0.2 | +4.3 / -4.7 / -0.3 | +2.0 / -3.3 / -0.2 | +1.2 / -2.6 / -0.1 | +0.7 / -2.6 / -0.0 |
| size1h1z | 120 C | +8.6 / -6.9 / -0.3 | +4.8 / -5.6 / -0.3 | +1.8 / -2.9 / -0.2 | +1.0 / -2.7 / -0.1 | +0.8 / -2.6 / +0.0 |
| size1h1z | 200 C | +9.3 / -8.7 / -0.4 | +4.3 / -8.5 / -0.5 | +1.1 / -3.5 / +0.0 | +1.1 / -3.5 / +0.0 | +1.0 / -3.2 / +0.0 |
| one_x1 | 90 C | +2.3 / -2.2 / -0.0 | +0.8 / -1.6 / -0.1 | +1.4 / -1.6 / +0.1 | +1.5 / -1.6 / +0.1 | +1.6 / -1.6 / +0.1 |
| one_x1 | 120 C | +2.5 / -2.3 / -0.0 | +0.8 / -1.8 / -0.1 | +1.3 / -1.8 / +0.1 | +1.4 / -1.8 / +0.1 | +1.3 / -1.7 / +0.1 |
| one_x1 | 200 C | +2.3 / -2.7 / -0.1 | +1.0 / -1.9 / -0.0 | +0.8 / -1.9 / +0.1 | +0.8 / -1.9 / +0.1 | +0.8 / -2.0 / +0.1 |
| one_x2 | 90 C | +1.3 / -2.6 / -0.2 | +0.9 / -3.2 / -0.0 | +0.7 / -3.2 / +0.1 | +0.7 / -3.2 / +0.1 | +0.7 / -3.2 / +0.2 |
| one_x2 | 120 C | +1.7 / -3.3 / -0.3 | +1.0 / -3.4 / -0.0 | +0.7 / -3.4 / +0.1 | +0.7 / -3.4 / +0.1 | +0.7 / -3.3 / +0.1 |
| one_x2 | 200 C | +1.9 / -3.6 / -0.2 | +1.2 / -3.6 / -0.0 | +0.8 / -3.6 / +0.1 | +0.8 / -3.6 / +0.1 | +0.8 / -3.6 / +0.1 |
| size90min3z | 90 C | +7.7 / -7.9 / -0.6 | +3.8 / -6.4 / -0.5 | +1.7 / -3.4 / -0.2 | +1.2 / -3.4 / -0.1 | +0.9 / -3.2 / +0.0 |
| size90min3z | 120 C | +7.4 / -8.0 / -0.5 | +3.4 / -7.3 / -0.5 | +1.4 / -3.7 / -0.2 | +1.2 / -3.7 / -0.0 | +0.9 / -3.2 / +0.0 |
| size90min3z | 200 C | +6.6 / -9.1 / -0.6 | +3.5 / -7.1 / -0.4 | +0.9 / -3.6 / +0.0 | +0.9 / -3.6 / +0.0 | +1.2 / -3.5 / +0.0 |
| own_bare | 90 C | +9.6 / -6.6 / -0.1 | +5.1 / -6.6 / -0.1 | +2.9 / -4.7 / +0.0 | +2.5 / -4.7 / +0.1 | +2.8 / -4.7 / +0.0 |
| own_bare | 120 C | +9.2 / -6.3 / -0.1 | +5.6 / -6.7 / -0.1 | +2.7 / -4.9 / -0.0 | +2.7 / -4.9 / +0.0 | +3.0 / -4.9 / +0.0 |
| own_bare | 200 C | +8.6 / -7.4 / -0.0 | +5.7 / -5.5 / -0.1 | +3.5 / -5.5 / +0.0 | +3.5 / -5.5 / +0.0 | +3.7 / -5.5 / +0.0 |
| own_tube | 90 C | +3.4 / -2.6 / +0.1 | +1.7 / -1.6 / -0.0 | +1.9 / -1.6 / +0.1 | +2.0 / -1.6 / +0.2 | +2.1 / -1.6 / +0.2 |
| own_tube | 120 C | +2.1 / -2.1 / -0.0 | +1.1 / -1.7 / -0.0 | +1.6 / -1.6 / +0.1 | +1.7 / -1.6 / +0.1 | +1.8 / -1.7 / +0.1 |
| own_tube | 200 C | +2.3 / -3.2 / -0.0 | +1.2 / -1.9 / -0.0 | +1.2 / -1.9 / +0.1 | +1.2 / -2.0 / +0.1 | +1.2 / -1.9 / +0.1 |
| ownerkiln | 90 C | +1.1 / -5.0 / -1.3 | +2.8 / -4.8 / +0.2 | +3.7 / -4.7 / +0.9 | +3.9 / -4.7 / +0.9 | +4.1 / -4.7 / +1.0 |
| ownerkiln | 120 C | +1.6 / -4.0 / -0.9 | +2.9 / -3.9 / +0.5 | +3.8 / -3.8 / +1.1 | +4.1 / -3.8 / +1.2 | +4.2 / -4.0 / +1.2 |
| ownerkiln | 200 C | +2.0 / -3.2 / -0.2 | +2.5 / -3.2 / +0.7 | +3.6 / -3.2 / +1.1 | +3.9 / -3.2 / +1.2 | +4.2 / -3.2 / +1.4 |

Full tables follow (reading mean / peak / trough, entry overshoot of the reading, element node peak, relay on-edges per hour per zone). `ent` = entry overshoot of the reading in the first 20 minutes, `el` = peak of the element node.


### Hold 90 C after a ramp of 60 C/h (reading: mean / peak / trough, entry overshoot of the reading, element node peak, relay on-edges per hour per zone; three replicates averaged)

| plant (gains) | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 (oracle) | 88.9 / 104.0 / 73.8; ent 11.5; el 150; 8/h | 90.1 / 99.4 / 80.1; ent 8.9; el 135; 14/h | 89.8 / 94.7 / 84.6; ent 3.9; el 118; 30/h | 89.9 / 92.9 / 85.9; ent 2.4; el 112; 44/h | 90.0 / 91.1 / 87.8; ent 1.1; el 107; 60/h |
| size1h1z (oracle) | 89.8 / 98.9 / 81.9; ent 6.3; el 121; 9/h | 89.7 / 94.3 / 85.3; ent 2.7; el 108; 15/h | 89.8 / 92.0 / 86.7; ent 1.1; el 100; 31/h | 89.9 / 91.2 / 87.4; ent 1.0; el 97; 46/h | 90.0 / 90.7 / 87.4; ent 0.7; el 97; 60/h |
| one_x1 (oracle) | 90.0 / 92.3 / 87.8; ent 2.3; el 109; 8/h | 89.9 / 90.8 / 88.4; ent 0.8; el 102; 15/h | 90.1 / 91.4 / 88.4; ent 1.4; el 101; 29/h | 90.1 / 91.5 / 88.4; ent 1.5; el 101; 43/h | 90.1 / 91.6 / 88.4; ent 1.6; el 102; 57/h |
| one_x2 (oracle) | 89.8 / 91.3 / 87.4; ent 0.4; el 102; 10/h | 90.0 / 90.9 / 86.8; ent 0.9; el 99; 19/h | 90.1 / 90.7 / 86.8; ent 0.7; el 99; 35/h | 90.1 / 90.7 / 86.8; ent 0.7; el 99; 48/h | 90.2 / 90.7 / 86.8; ent 0.7; el 99; 60/h |
| size90min3z (oracle) | 89.4 / 97.7 / 82.1; ent 5.1; el 112; 10/h | 89.5 / 93.8 / 83.6; ent 2.1; el 103; 17/h | 89.8 / 91.7 / 86.6; ent 1.0; el 97; 33/h | 89.9 / 91.2 / 86.6; ent 0.9; el 95; 47/h | 90.0 / 90.9 / 86.8; ent 0.9; el 95; 60/h |
| own_bare (oracle) | 89.9 / 99.6 / 83.4; ent 9.1; el 105; 10/h | 89.9 / 95.1 / 83.4; ent 5.1; el 99; 17/h | 90.0 / 92.9 / 85.3; ent 2.9; el 95; 32/h | 90.1 / 92.5 / 85.3; ent 2.5; el 95; 40/h | 90.0 / 92.8 / 85.3; ent 2.8; el 96; 60/h |
| own_tube (oracle) | 90.1 / 93.4 / 87.4; ent 3.4; el 115; 8/h | 90.0 / 91.7 / 88.4; ent 1.7; el 103; 14/h | 90.1 / 91.9 / 88.4; ent 1.9; el 103; 28/h | 90.2 / 92.0 / 88.4; ent 2.0; el 104; 42/h | 90.2 / 92.1 / 88.4; ent 2.1; el 104; 56/h |
| ownerkiln (boot) | 88.7 / 91.1 / 85.0; ent 1.1; el 117; 12/h | 90.2 / 92.8 / 85.2; ent 2.8; el 116; 23/h | 90.9 / 93.7 / 85.3; ent 3.7; el 116; 33/h | 90.9 / 93.9 / 85.3; ent 3.9; el 116; 39/h | 91.0 / 94.1 / 85.3; ent 4.1; el 116; 41/h |

### Hold 90 C after a ramp of 150 C/h (reading: mean / peak / trough, entry overshoot of the reading, element node peak, relay on-edges per hour per zone; three replicates averaged)

| plant (gains) | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 (oracle) | 89.2 / 103.8 / 69.1; ent 10.2; el 150; 8/h | 89.4 / 98.9 / 74.9; ent 7.1; el 134; 15/h | 89.6 / 94.8 / 82.8; ent 3.2; el 118; 30/h | 90.0 / 93.2 / 86.3; ent 2.9; el 113; 44/h | 90.1 / 92.0 / 86.0; ent 2.0; el 113; 60/h |
| size1h1z (oracle) | 89.1 / 98.9 / 77.3; ent 6.6; el 121; 10/h | 89.2 / 94.2 / 78.8; ent 1.5; el 109; 17/h | 89.8 / 92.0 / 84.4; ent 1.4; el 100; 32/h | 90.0 / 91.6 / 84.4; ent 1.6; el 99; 47/h | 90.0 / 91.3 / 84.3; ent 1.3; el 99; 60/h |
| one_x1 (oracle) | 90.0 / 92.9 / 86.1; ent 2.9; el 115; 8/h | 90.3 / 93.8 / 86.2; ent 3.8; el 114; 14/h | 90.5 / 94.3 / 86.2; ent 4.3; el 114; 26/h | 90.6 / 94.3 / 86.2; ent 4.3; el 114; 39/h | 90.6 / 94.3 / 86.2; ent 4.3; el 114; 53/h |
| one_x2 (oracle) | 89.8 / 91.5 / 82.2; ent 1.1; el 107; 12/h | 90.1 / 91.6 / 82.2; ent 1.5; el 107; 21/h | 90.2 / 91.5 / 82.2; ent 1.4; el 107; 36/h | 90.3 / 91.5 / 82.2; ent 1.4; el 107; 48/h | 90.3 / 91.4 / 82.1; ent 1.4; el 107; 60/h |
| size90min3z (oracle) | 88.8 / 97.8 / 74.1; ent 1.2; el 112; 10/h | 89.3 / 93.7 / 81.7; ent 2.3; el 103; 17/h | 89.8 / 91.7 / 83.0; ent 1.2; el 97; 34/h | 89.9 / 91.7 / 83.0; ent 1.3; el 96; 47/h | 90.0 / 91.6 / 82.6; ent 1.4; el 97; 60/h |
| own_bare (oracle) | 89.8 / 99.6 / 75.8; ent 9.2; el 106; 11/h | 89.9 / 95.7 / 80.3; ent 5.7; el 100; 19/h | 90.1 / 94.0 / 80.3; ent 4.0; el 99; 33/h | 90.1 / 94.0 / 80.3; ent 4.0; el 99; 40/h | 90.0 / 94.3 / 80.0; ent 4.3; el 99; 59/h |
| own_tube (oracle) | 90.4 / 95.5 / 85.8; ent 5.5; el 123; 7/h | 90.5 / 95.1 / 86.4; ent 5.1; el 116; 13/h | 90.7 / 95.5 / 86.4; ent 5.5; el 116; 25/h | 90.7 / 95.5 / 86.4; ent 5.5; el 116; 38/h | 90.8 / 95.7 / 86.3; ent 5.7; el 116; 51/h |
| ownerkiln (boot) | 88.2 / 93.5 / 72.8; ent 3.5; el 138; 13/h | 89.8 / 95.4 / 72.5; ent 5.4; el 139; 23/h | 90.5 / 96.2 / 72.5; ent 6.2; el 140; 33/h | 90.5 / 96.4 / 72.4; ent 6.4; el 139; 37/h | 90.6 / 96.3 / 72.1; ent 6.3; el 138; 41/h |

### Hold 120 C after a ramp of 60 C/h (reading: mean / peak / trough, entry overshoot of the reading, element node peak, relay on-edges per hour per zone; three replicates averaged)

| plant (gains) | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 (oracle) | 119.4 / 137.7 / 102.8; ent 12.3; el 183; 11/h | 119.7 / 129.6 / 108.4; ent 7.9; el 165; 21/h | 119.9 / 124.9 / 113.5; ent 4.3; el 150; 39/h | 119.9 / 121.7 / 117.7; ent 1.4; el 144; 60/h | 120.0 / 121.4 / 117.3; ent 1.4; el 143; 60/h |
| size1h1z (oracle) | 119.7 / 128.6 / 113.1; ent 7.0; el 151; 12/h | 119.7 / 124.8 / 114.4; ent 3.5; el 139; 22/h | 119.8 / 121.8 / 117.1; ent 1.0; el 130; 42/h | 119.9 / 121.0 / 117.3; ent 1.0; el 128; 60/h | 120.0 / 120.8 / 117.4; ent 0.8; el 128; 60/h |
| one_x1 (oracle) | 120.0 / 122.5 / 117.7; ent 1.9; el 140; 11/h | 119.9 / 120.8 / 118.2; ent 0.7; el 131; 20/h | 120.1 / 121.3 / 118.2; ent 1.3; el 131; 38/h | 120.1 / 121.4 / 118.2; ent 1.4; el 131; 58/h | 120.1 / 121.3 / 118.3; ent 1.3; el 131; 60/h |
| one_x2 (oracle) | 119.7 / 121.7 / 116.7; ent 0.6; el 132; 14/h | 120.0 / 121.0 / 116.6; ent 0.5; el 128; 24/h | 120.1 / 120.7 / 116.6; ent 0.6; el 128; 44/h | 120.1 / 120.7 / 116.6; ent 0.6; el 128; 60/h | 120.1 / 120.7 / 116.7; ent 0.7; el 128; 60/h |
| size90min3z (oracle) | 119.5 / 127.4 / 112.0; ent 5.8; el 143; 13/h | 119.5 / 123.4 / 112.7; ent 2.6; el 134; 22/h | 119.8 / 121.4 / 116.3; ent 1.0; el 127; 44/h | 120.0 / 121.2 / 116.3; ent 1.0; el 126; 60/h | 120.0 / 120.9 / 116.8; ent 0.9; el 126; 60/h |
| own_bare (oracle) | 119.9 / 129.2 / 113.7; ent 8.7; el 135; 13/h | 119.9 / 125.6 / 113.3; ent 5.6; el 130; 22/h | 120.0 / 122.7 / 115.1; ent 2.7; el 126; 37/h | 120.0 / 122.7 / 115.1; ent 2.7; el 126; 59/h | 120.0 / 123.0 / 115.1; ent 3.0; el 126; 60/h |
| own_tube (oracle) | 120.0 / 122.1 / 117.9; ent 1.7; el 141; 11/h | 120.0 / 121.1 / 118.3; ent 1.1; el 133; 20/h | 120.1 / 121.6 / 118.4; ent 1.6; el 133; 39/h | 120.1 / 121.7 / 118.4; ent 1.7; el 133; 56/h | 120.1 / 121.8 / 118.3; ent 1.8; el 134; 58/h |
| ownerkiln (boot) | 119.1 / 121.6 / 116.0; ent 1.6; el 145; 18/h | 120.5 / 122.9 / 116.1; ent 2.9; el 146; 29/h | 121.1 / 123.8 / 116.2; ent 3.8; el 146; 39/h | 121.2 / 124.1 / 116.2; ent 4.1; el 146; 41/h | 121.2 / 124.2 / 116.0; ent 4.2; el 145; 44/h |

### Hold 120 C after a ramp of 150 C/h (reading: mean / peak / trough, entry overshoot of the reading, element node peak, relay on-edges per hour per zone; three replicates averaged)

| plant (gains) | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 (oracle) | 119.8 / 138.1 / 101.7; ent 13.7; el 183; 11/h | 119.5 / 129.1 / 103.7; ent 6.9; el 164; 21/h | 119.6 / 124.9 / 113.0; ent 3.5; el 150; 39/h | 120.0 / 122.1 / 114.3; ent 2.1; el 144; 60/h | 120.1 / 122.1 / 115.6; ent 2.1; el 145; 60/h |
| size1h1z (oracle) | 119.2 / 128.6 / 106.6; ent 5.1; el 150; 12/h | 119.2 / 124.8 / 108.0; ent 1.8; el 139; 23/h | 119.8 / 121.8 / 113.5; ent 1.3; el 130; 43/h | 119.9 / 121.3 / 113.5; ent 1.3; el 130; 60/h | 120.0 / 121.4 / 113.8; ent 1.4; el 130; 60/h |
| one_x1 (oracle) | 119.9 / 122.0 / 115.7; ent 2.0; el 143; 11/h | 120.2 / 123.1 / 115.9; ent 3.1; el 143; 19/h | 120.3 / 123.5 / 115.9; ent 3.5; el 143; 38/h | 120.3 / 123.5 / 115.9; ent 3.5; el 143; 56/h | 120.3 / 123.5 / 115.8; ent 3.5; el 143; 57/h |
| one_x2 (oracle) | 119.8 / 121.8 / 111.7; ent 1.7; el 136; 16/h | 120.1 / 121.3 / 111.7; ent 1.3; el 136; 27/h | 120.2 / 121.4 / 111.7; ent 1.4; el 136; 45/h | 120.2 / 121.4 / 111.7; ent 1.4; el 136; 60/h | 120.2 / 121.4 / 111.6; ent 1.4; el 136; 60/h |
| size90min3z (oracle) | 118.7 / 127.4 / 101.8; ent 0.7; el 143; 13/h | 119.4 / 123.4 / 112.4; ent 2.1; el 134; 24/h | 119.8 / 121.7 / 112.4; ent 1.6; el 127; 43/h | 119.9 / 121.7 / 112.4; ent 1.6; el 127; 60/h | 120.0 / 121.5 / 112.5; ent 1.4; el 127; 60/h |
| own_bare (oracle) | 119.8 / 129.7 / 105.5; ent 9.7; el 136; 14/h | 120.0 / 126.0 / 109.7; ent 6.0; el 131; 24/h | 120.0 / 124.7 / 109.7; ent 4.7; el 130; 37/h | 120.0 / 124.7 / 109.7; ent 4.7; el 130; 58/h | 120.0 / 125.1 / 109.8; ent 5.1; el 130; 60/h |
| own_tube (oracle) | 120.0 / 123.2 / 116.0; ent 3.2; el 145; 11/h | 120.3 / 124.8 / 116.0; ent 4.8; el 148; 19/h | 120.4 / 124.9 / 116.0; ent 4.9; el 148; 36/h | 120.5 / 124.9 / 116.0; ent 4.9; el 148; 53/h | 120.5 / 125.0 / 116.0; ent 5.0; el 149; 55/h |
| ownerkiln (boot) | 118.8 / 123.7 / 104.8; ent 3.7; el 164; 18/h | 120.4 / 126.2 / 104.7; ent 6.2; el 165; 29/h | 120.9 / 126.9 / 104.6; ent 6.9; el 166; 39/h | 121.1 / 127.1 / 104.6; ent 7.1; el 166; 41/h | 121.1 / 127.0 / 104.4; ent 7.0; el 164; 48/h |

### Hold 200 C after a ramp of 60 C/h (reading: mean / peak / trough, entry overshoot of the reading, element node peak, relay on-edges per hour per zone; three replicates averaged)

| plant (gains) | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 (oracle) | 199.6 / 215.5 / 180.8; ent 13.5; el 261; 21/h | 200.0 / 210.9 / 188.3; ent 10.3; el 245; 34/h | 200.1 / 202.2 / 196.8; ent 1.1; el 229; 60/h | 200.1 / 202.2 / 195.7; ent 2.0; el 231; 60/h | 200.0 / 201.7 / 197.0; ent 1.6; el 231; 60/h |
| size1h1z (oracle) | 199.6 / 209.3 / 191.3; ent 6.5; el 230; 21/h | 199.5 / 204.3 / 191.5; ent 2.4; el 219; 36/h | 200.0 / 201.1 / 196.5; ent 1.0; el 212; 60/h | 200.0 / 201.1 / 196.5; ent 1.0; el 212; 60/h | 200.0 / 201.0 / 196.8; ent 1.0; el 212; 60/h |
| one_x1 (oracle) | 199.9 / 202.3 / 197.3; ent 2.1; el 218; 20/h | 200.0 / 201.0 / 198.1; ent 0.9; el 210; 35/h | 200.1 / 200.8 / 198.1; ent 0.8; el 210; 60/h | 200.1 / 200.8 / 198.1; ent 0.8; el 210; 60/h | 200.1 / 200.8 / 198.0; ent 0.8; el 211; 60/h |
| one_x2 (oracle) | 199.8 / 201.9 / 196.4; ent 1.3; el 212; 22/h | 200.0 / 201.2 / 196.4; ent 0.7; el 207; 37/h | 200.1 / 200.8 / 196.4; ent 0.7; el 207; 60/h | 200.1 / 200.8 / 196.4; ent 0.7; el 207; 60/h | 200.1 / 200.8 / 196.4; ent 0.7; el 207; 60/h |
| size90min3z (oracle) | 199.4 / 206.6 / 190.9; ent 5.1; el 223; 22/h | 199.6 / 203.5 / 192.9; ent 1.9; el 213; 36/h | 200.0 / 200.9 / 196.4; ent 0.9; el 208; 60/h | 200.0 / 200.9 / 196.4; ent 0.9; el 208; 60/h | 200.0 / 201.2 / 196.5; ent 1.1; el 208; 60/h |
| own_bare (oracle) | 200.0 / 208.6 / 192.6; ent 8.3; el 215; 21/h | 199.9 / 205.7 / 194.5; ent 5.6; el 211; 32/h | 200.0 / 203.5 / 194.5; ent 3.5; el 208; 60/h | 200.0 / 203.5 / 194.5; ent 3.5; el 208; 60/h | 200.0 / 203.7 / 194.5; ent 3.7; el 208; 60/h |
| own_tube (oracle) | 200.0 / 202.3 / 196.8; ent 2.0; el 221; 19/h | 200.0 / 201.2 / 198.1; ent 0.8; el 213; 33/h | 200.1 / 201.2 / 198.1; ent 1.2; el 213; 60/h | 200.1 / 201.2 / 198.0; ent 1.2; el 213; 60/h | 200.1 / 201.2 / 198.1; ent 1.2; el 213; 60/h |
| ownerkiln (boot) | 199.8 / 202.0 / 196.8; ent 2.0; el 223; 30/h | 200.7 / 202.5 / 196.8; ent 2.5; el 224; 39/h | 201.1 / 203.6 / 196.8; ent 3.6; el 224; 45/h | 201.2 / 203.9 / 196.8; ent 3.9; el 224; 49/h | 201.4 / 204.2 / 196.8; ent 4.2; el 224; 58/h |

### Hold 200 C after a ramp of 150 C/h (reading: mean / peak / trough, entry overshoot of the reading, element node peak, relay on-edges per hour per zone; three replicates averaged)

| plant (gains) | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 (oracle) | 199.7 / 215.0 / 181.6; ent 13.4; el 260; 20/h | 199.7 / 211.0 / 187.7; ent 9.2; el 245; 34/h | 200.0 / 202.3 / 194.4; ent 2.2; el 231; 60/h | 200.0 / 202.3 / 194.4; ent 2.2; el 231; 60/h | 200.1 / 202.4 / 194.9; ent 2.4; el 232; 60/h |
| size1h1z (oracle) | 199.3 / 208.5 / 184.4; ent 5.8; el 230; 21/h | 199.5 / 204.3 / 192.9; ent 2.2; el 219; 36/h | 200.0 / 201.3 / 193.2; ent 1.3; el 213; 60/h | 200.0 / 201.3 / 193.2; ent 1.3; el 213; 60/h | 200.0 / 201.6 / 193.5; ent 1.6; el 213; 60/h |
| one_x1 (oracle) | 199.9 / 202.2 / 195.0; ent 1.7; el 219; 20/h | 200.0 / 201.7 / 195.0; ent 1.7; el 219; 34/h | 200.1 / 201.9 / 195.0; ent 1.9; el 219; 60/h | 200.1 / 201.9 / 195.0; ent 1.9; el 219; 60/h | 200.1 / 201.9 / 195.0; ent 1.9; el 219; 60/h |
| one_x2 (oracle) | 199.8 / 202.2 / 190.5; ent 0.5; el 212; 26/h | 200.0 / 201.5 / 190.5; ent 1.2; el 212; 39/h | 200.1 / 201.5 / 190.5; ent 1.2; el 212; 60/h | 200.1 / 201.5 / 190.5; ent 1.2; el 212; 60/h | 200.1 / 201.4 / 190.6; ent 1.1; el 212; 60/h |
| size90min3z (oracle) | 198.8 / 206.6 / 182.5; ent 2.8; el 223; 22/h | 199.6 / 203.5 / 192.2; ent 1.7; el 213; 37/h | 200.0 / 201.8 / 192.2; ent 1.8; el 209; 60/h | 200.0 / 201.8 / 192.2; ent 1.8; el 209; 60/h | 200.0 / 201.8 / 192.1; ent 1.6; el 209; 60/h |
| own_bare (oracle) | 199.9 / 210.9 / 185.1; ent 10.9; el 218; 21/h | 200.0 / 205.8 / 189.5; ent 5.7; el 211; 33/h | 200.1 / 205.5 / 189.5; ent 5.5; el 211; 60/h | 200.1 / 205.5 / 189.5; ent 5.5; el 211; 60/h | 200.1 / 205.7 / 189.5; ent 5.7; el 212; 60/h |
| own_tube (oracle) | 199.9 / 202.3 / 195.1; ent 1.9; el 224; 20/h | 200.1 / 202.5 / 195.1; ent 2.5; el 225; 32/h | 200.2 / 202.8 / 195.1; ent 2.9; el 225; 59/h | 200.2 / 202.9 / 195.1; ent 2.9; el 225; 59/h | 200.2 / 202.9 / 195.0; ent 2.9; el 225; 60/h |
| ownerkiln (boot) | 200.3 / 204.6 / 188.3; ent 4.6; el 236; 31/h | 201.6 / 206.8 / 188.2; ent 6.8; el 237; 41/h | 202.0 / 207.8 / 188.2; ent 7.8; el 237; 47/h | 202.1 / 208.0 / 188.2; ent 8.0; el 237; 51/h | 202.2 / 208.1 / 188.1; ent 8.1; el 236; 59/h |


What the tables say:

- The error is ripple, not offset. Mean minus level is within 0.3 C at every setting except 10 s and 5 s on `small20`, `size90min3z` and `ownerkiln` (down to -1.3 C at 90 C, 10 s). Peak and trough shrink almost in proportion to the minimum on-time: `small20` at 90 C, peak above level 14.0, 9.4, 4.7, 2.9, 1.1 C for 10, 5, 2, 1 s and none; `size90min3z` 7.7, 3.8, 1.7, 1.2, 0.9.
- Most of the gain is between 10 s and 2 s. Going from 2 s to 1 s removes a further 0.4 to 1.8 C of peak on `small20`, `size1h1z`, `size90min3z` and `own_bare` (3.2 C only on `small20` at 120 C, where the 2.2 s of on-time per window is just above the setting); `one_x1`, `one_x2`, `own_tube` change by less than 0.5 C. Going from 1 s to "none" changes up to 1.8 C (`small20` at 90 C, 2.9 to 1.1) and adds up to 16 edges per hour (60 per hour is the cap: one pulse per window).
- Kilns that are large or have a tube thermocouple gain little: `one_x1`, `one_x2` and `own_tube` are already within 2 to 3.5 C at 10 s (the owner's kiln is of this kind). Bare-thermocouple kilns and small kilns gain 5 to 13 C of peak.
- The 200 C control behaves like the low holds on small kilns (`small20` peak 15.5 to 2.2 C; at 200 C the duty is 0.066, still under 0.167) and like them on tube kilns (small gain). The mechanism is the same all the way up to the point where the hold duty reaches 1/6, which no plant of this list does below 200 C except the `ownerkiln` bottom zone.
- Ramp rate matters little: the 150 C/h rows carry a deeper trough at entry (the ramp-to-hold hand-over) on every plant, independent of the minimum on-time; compare the 60 and 150 C/h tables.
- Entry overshoot after the exact rendering stays 2 to 5 C on the bare three-zone plant (`own_bare` 2.8 C at 60 C/h, 4.3 to 5.7 C at 150 C/h) and 5.5 C on `own_tube` and 6.3 to 8.1 C on `ownerkiln` at 150 C/h. That is the loop (LOWHOLD-ENTRY), which no minimum on-time touches.
- `ownerkiln` (bootstrap gains, no model) goes the other way: at 90 C the mean is 1.3 C below the level at 10 s and 0.9 to 1.0 C ABOVE it at 2 s and below, the entry overshoot grows from 1.1 C to 3.7 to 4.1 C (60 C/h) and from 3.5 to 6.3 C (150 C/h), the 200 C control shows the same (+4.2 C entry). That is over-firing of the kind the owner counts as bad as under-firing. The cause was not traced; the three replicates agree. It is a plant whose bottom zone holds at duty 0.08 to 0.18 and whose gains here are a first-firing PI; do not read it as a prediction for the real kiln (its stored gains differ), but it is the one row where a shorter minimum made the hold worse and it needs the real-kiln-gains rerun listed under "Not done".

## Q2. Where the error comes from

The code (HEAD version of `firmware/KilnFW/App/drivers/control/heater_output.c`, line numbers of that file):

1. `:79-81` the effective minimum on-time is `max(configured, HEATER_MIN_ON_MS_FLOOR)`; the floor is a constant (`heater_output.h:49`, 10000 ms, owner 2026-08-28), so no stored configuration can go below 10 s. The zones page input also starts at 10000 (`zones_page.html:1725-1726`) and the config layer requires `window >= 3 x max(min_on, 10 s)` (`zones_config_accessors.h:393-422`).
2. `:106-110` at each window start `on_ms = duty x window`; below the minimum it is set to 0 ("rendered as off, not rounded up", `:108`); within `min_off` of the window it becomes a full window (`:110`). The shortfall is NOT carried to the next window (the carry accumulator of LOWDUTY would have done that; it was not adopted).
3. `:128-129` once the relay is on, an off decision waits until 10 s of continuous on-time.
4. There is no dither or skip logic in the executor or the relay output code for a sub-minimum duty. The only compensation is the PID integral: the commanded duty climbs until `duty x 60 s` reaches the minimum (command >= 0.167), a pulse of at least 10 s fires, the integral unwinds and the cycle repeats. The windows that render nothing while the duty is positive arm guard 3's "held off" input (`profile_executor.c:2566-2572`, SR-10). The first-heat cap lifts its limit to one minimum pulse (`autotune_boot_pi.c:179-187`).
5. Everything that sizes a pulse reads the same constant: `HEATER_DEFAULT_MIN_ON_MS` (`heater_output.h:84-86`), the executor's per-zone configuration (`profile_executor_run.c:1436-1440`, `profile_executor_config_reload.c:165-177`), the ridethrough window band (`profile_executor_ridethru.c:500-501`).

Measured consequence. At 90 C the plants ask for 1.5 s of on-time per window, so with a 10 s minimum a pulse fires about every `10 s / 0.025 = 400 s` (9 per hour; measured 7.5 to 12 per hour). Each pulse puts 10 s of full power into a small mass and the reading rides the pulse: the swing is the pulse energy over the heat capacity, which is why the peak above level falls almost linearly with the minimum (Q1). The mean is right at every setting (the integral corrects the average), so the error is quantisation of the pulse energy in time, not a bias of the average duty. At the exact rendering the remaining 1 to 3 C on bare and small kilns is the loop (entry hand-over, the bare sensor's own response): `own_bare` 2.8 C at 60 C/h, `small20` 1.1 C. The dither or skip logic that would have added accuracy at 10 s does not exist; the carry that LOWDUTY measured (rounds 3 to 4c) is the attempt that was not adopted, and this study shows it was aiming at the wrong lever: the minimum itself.

## Q3. Relay wear

Relay on-edges (off to on) per firing and zone, from `res.relay_cycles_zone` (commanded edges of the heater output state, which is what `relay_cycles` counts), mean of three replicates. In brackets: firings to 100,000 edges for the busiest zone. For reference only: a typical mechanical power relay or contactor is rated in the order of 100,000 electrical operations at rated load (the firmware's own default for a contactor is 100,000 and for a mercury relay 1,000,000, `docs/RELAY_LIFE_BUDGET.md`) and a solid-state relay has no contact wear; these are typical data-sheet orders of magnitude, not measured here, and the real life depends on the load, the inrush and the relay.


### Relay on-edges per firing per zone (bottom/middle/top; mean of three replicates, rounded) and firings to 100,000 for the busiest zone

| plant, profile | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20, cone04 | 298 (336) | 348 (287) | 373 (268) | 373 (268) | 374 (268) |
| small20, cone04c | 317 (315) | 384 (260) | 445 (225) | 491 (204) | 535 (187) |
| small20, cone6 | 338 (296) | 387 (259) | 411 (243) | 411 (243) | 411 (244) |
| size90min3z, cone04 | 376/375/375 (266) | 376/375/375 (266) | 376/375/375 (266) | 376/375/375 (266) | 376/375/375 (266) |
| size90min3z, cone04c | 396/395/395 (253) | 432/431/432 (231) | 483/483/483 (207) | 512/512/512 (195) | 538/537/538 (186) |
| size90min3z, cone6 | 410/409/410 (244) | 410/409/410 (244) | 410/409/410 (244) | 410/409/410 (244) | 410/410/410 (244) |
| own_tube, cone04 | 373/374/365 (267) | 376/377/366 (265) | 379/377/366 (264) | 379/377/366 (264) | 379/378/370 (264) |
| own_tube, cone04c | 395/401/402 (249) | 436/444/442 (225) | 475/482/478 (207) | 505/510/512 (195) | 535/543/536 (184) |
| own_tube, cone6 | 408/409/360 (244) | 411/413/361 (242) | 414/413/362 (242) | 414/413/362 (242) | 415/413/366 (241) |
| ownerkiln, cone04 | 250/464/275 (215) | 252/462/277 (216) | 253/463/278 (216) | 253/464/278 (215) | 262/486/281 (206) |
| ownerkiln, cone04c | 351/460/326 (217) | 404/490/361 (204) | 426/499/404 (201) | 427/503/437 (199) | 434/516/446 (194) |
| ownerkiln, cone6 | 271/480/256 (208) | 273/477/255 (210) | 273/478/256 (209) | 272/477/257 (209) | 276/495/280 (202) |


Small kiln = `small20`, medium = `size90min3z`, the owner kiln = `ownerkiln` (bootstrap gains) and the owner stock tube plant. Reading:

- Without a low hold (cone04, cone6) the edge count is hardly affected: 10 s to 1 s changes it by 0 to 75 per firing (0 to 25 %; the 75 is `small20`, whose first ramp passes low duty), because above duty 0.167 the window already fires 10 s or more and the zones spend almost the whole firing there. The extra edges exist only while the duty is below 0.167: the low holds and the first ramp.
- With a 2 h candling hold at 90 C (`cone04c`) a zone gains 30 to 70 edges at 5 s, 40 to 130 at 2 s, 40 to 175 at 1 s and 55 to 220 with no minimum, against 10 s. On the small kiln 317 per firing at 10 s becomes 445 at 2 s (+40 %), 535 exact (+69 %); on the 90 minute kiln 396 to 483 (+22 %) and 538 (+36 %).
- Per hour of hold at 90 C: 8 to 12 edges at 10 s, 14 to 23 at 5 s, 28 to 35 at 2 s, 39 to 48 at 1 s, 56 to 60 exact (the cap is one pulse per window, 60 per hour; `ownerkiln` 41).
- For a mechanical relay on a contactor budget of 100,000, the cone04c firing on the small kiln lasts 315 firings at 10 s, 260 at 5 s, 225 at 2 s, 204 at 1 s: the extra wear is 17 percent of life at 5 s (peak 14.0 to 9.4 C), 29 percent at 2 s (to 4.7 C) and 35 percent at 1 s (to 2.9 C). For an SSR it is zero by definition.

## Q4. Does any verdict depend on the minimum on-time

Report only; nothing fixed. The pins of `sim_realexec` (the real `profile_executor_run()` and `executor_task_entry()`, production guards, `docs/sim/REALEXEC_HARNESS.md`) are stated at the production 10 s; the harness was run with `KILN_LHM_MINON_MS` unset, 2000 and 1000, and every deviation printed. Files: `data/lowhold_minon/q4/rx_unset.txt`, `rx_2000.txt`, `rx_1000.txt`. The 10 s run passes all pins; 2 s fails 10 checks, 1 s fails 14. Only these rows change; every other row (all `onezone1a` rows, `dead-element-at-600-C`, `brtf6nom`, `c6h10`) has the same end state, the same trips and the same finish at 2 s and 1 s (end seconds within 7 s).

| row (pinned at 10 s) | 10 s | 2 s | 1 s |
|---|---|---|---|
| `brtf6slow`, fixed gains (a slow weak kiln, 3 zones) | DONE, 36153 s, cone -0.40 / -0.47 / -0.37 | DONE, 36466 s (+313 s), pin on hours (+-0.05 h) FAILS: 10.129 h against 10.043 h; cone -0.41 / -0.48 / -0.37 | DONE, 37473 s (+1320 s, 22 min), hours pin FAILS (10.409 h) and two cone pins FAIL: -0.24 / -0.43 / -0.27 |
| `brtf6slow` with thermal mass x1.1 (the finish-short row, FINSHORT-SENS) | guard 4 drift end, finished short, top zone, 34525 s, cone -0.94 / -1.00 / -1.06 | DONE at 40567 s (+6042 s, 1.7 h), not by the drift end (pins "ends reason drift_end" and "end second" FAIL), cone -0.38 / -0.47 / -0.36 | DONE at 35594 s (+1069 s), not by the drift end at the pinned second, tripping zone is not the top zone (3 pins FAIL), cone -0.44 / -0.50 / -0.38 |
| `g4follow` (a sliding reading, guard 4) | guard 4 FAULT at 33861 s | FAULT at 34812 s (+951 s) | no fault: DONE at 31352 s (verdict changes from fault to finish) |
| `g4follow weak element` (rule E: hand a weak zone to a peer) | DONE at 30637 s with one hand-off to zone 2 | FAULT by guard 4 at 17735 s, no hand-off (verdict changes from finish to fault) | the same as 2 s |
| `g4follow veto` | FAULT at 26021 s | FAULT at 26069 s (+48 s) | the same as 2 s |
| `g4follow small element veto` | guard 4 FAULT at 42832 s | no fault: DONE at 35769 s (verdict changes from fault to finish) | the same as 2 s |

So at a shorter minimum on-time three rows change between fault and finish (`g4follow` at 1 s only and `g4follow small element veto` go from fault to finish, `g4follow weak element` from finish to fault), the finish-short row changes its end reason and moves by 18 minutes to 1.7 h, and `brtf6slow` and `g4follow veto` move by 48 s to 22 minutes. These are the rows whose outcome is a threshold crossing (FINSHORT-SENS in the ROADMAP: the ramp lock toggles and the lead back-off rotates under seconds of on-time difference), and a window rendering that delivers its heat in several short pulses instead of one long one moves the arrival time of each zone by tens of seconds. The measurement shows the dependence; it does not say which end is "right". `g4follow weak element` (finish at 10 s, fault at 2 s and 1 s) is the row to read first: a weak zone that a rule today hands to a peer ends in a fault with the shorter minimum.

`sim_witness` (the witness-cone grid, 304 checks, `data/lowhold_minon/q4/wit_*.txt`) was run with the variable unset, 2000 and 1000: all three print 304 checks, 0 failed, the same one known miss, and identical output line for line except the elapsed-time line. The reason is structural: `sim_witness.c` does not link `heater_output.c` (its plant is driven by duty directly), so the witness verdicts cannot depend on the minimum on-time in this harness; the run shows no dependence, not an independence of the real relay path.

Autotune and feed-forward. `sim_realexec` does not run an autotune and the feedforward models used in its rows are fixed; `sim_at_e3q` and `sim_autotune_m1` (the autotune engines) were NOT run at 2 s and 1 s (the scratch switch reaches the executor's heater output only; the autotune's relay-feedback path uses its own call of `heater_output_duty_relay_step` with the same floor, so it is switched too, but that run is the open follow-up listed below). Guard 3's "held off" input (`profile_executor.c:2566-2572`) is armed far less often with a shorter minimum; no row of `sim_realexec` pins that input directly, and none of the changed rows above is a guard 3 trip.

## Q5. Is the benefit confined to low holds

Yes. Cone offset and end time against the 10 s setting for the three firings, three replicates (`data/lowhold_minon/q5_deltas.txt`, tables in the next listing):

- Cone 04 and cone 6 without a candling hold: cone differences at 5 s, 2 s, 1 s are 0.000 to 0.011 on every plant except `ownerkiln` cone 6 (-0.015 and -0.020 at 5 s and 2 s, -0.064 at 1 s, -0.149 with no minimum; its replicate range is 0.027) and `own_bare` cone 6 with no minimum (+0.132; replicate range 0.478 at 10 s). End-time differences are 0.000 to 0.004 h except `small20` (-0.03 to -0.04 h, about 2 min, replicate range 0.011 to 0.035 h), `ownerkiln` (cone 6: -0.016 h at 5 s to -0.076 h with no minimum; cone 04 with no minimum +0.032 h) and `own_bare` cone 6 with no minimum (+0.062 h). With no candling hold the firings spend almost no time at low duty, so nothing changes (effects under 0.02 cone are noise).
- Cone 04 with a 2 h candling hold: cone differences are within 0.011 on `small20`, `size1h1z`, `one_x1`, `size90min3z`, `own_tube` at every setting; `own_bare` -0.046 at 5 s (replicate range 0.039), -0.011 to -0.026 at the others; `ownerkiln` (bootstrap gains) +0.034 to +0.062 (replicate range 0.044), toward over-fire. End times are 0.03 to 0.09 h (2 to 5 minutes) shorter on `small20`, `one_x1`, `size90min3z`, `own_bare` (replicate ranges at 10 s 0.007 to 0.073 h; cause not traced), unchanged on `own_tube` and `size1h1z`, and +0.015 to +0.046 h on `ownerkiln`.
- The benefit is therefore confined to the low holds and the first ramp: no cone or end-time gain above noise, only the hold temperature itself (Q1). The one set of rows where a shorter minimum moves a cone beyond the replicate range is `ownerkiln` (bootstrap gains) at cone 6 and cone 04c, 0.05 to 0.15 cone, with the sign toward over-fire for the candled bisque and toward the plan for cone 6 (offset -0.149 with no minimum); its cause was not traced.

Full cone and end-time table (end time in hours, cone offset mean over the zones with the replicate range in brackets, relay edges per zone per firing):


### Firing cone04: end time (h), cone offset mean over zones, relay on-edges per zone per firing (mean of three replicates; range of the cone offset in brackets)

| plant | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 | 6.25 h, +0.18 (+0.17..+0.18), 298 | 6.21 h, +0.17 (+0.16..+0.18), 348 | 6.21 h, +0.17 (+0.16..+0.18), 373 | 6.21 h, +0.17 (+0.16..+0.18), 373 | 6.22 h, +0.18 (+0.16..+0.19), 374 |
| size1h1z | 6.19 h, +0.15 (+0.14..+0.16), 352 | 6.19 h, +0.15 (+0.14..+0.15), 372 | 6.19 h, +0.15 (+0.14..+0.15), 372 | 6.19 h, +0.15 (+0.14..+0.15), 372 | 6.19 h, +0.15 (+0.15..+0.15), 372 |
| one_x1 | 6.25 h, +0.18 (+0.18..+0.18), 374 | 6.26 h, +0.18 (+0.18..+0.18), 376 | 6.26 h, +0.18 (+0.18..+0.18), 376 | 6.26 h, +0.18 (+0.18..+0.18), 376 | 6.26 h, +0.18 (+0.17..+0.18), 376 |
| size90min3z | 6.26 h, +0.23 (+0.23..+0.24), 375 | 6.26 h, +0.23 (+0.23..+0.24), 375 | 6.26 h, +0.23 (+0.23..+0.24), 375 | 6.26 h, +0.23 (+0.23..+0.24), 375 | 6.25 h, +0.23 (+0.23..+0.23), 375 |
| own_bare | 6.65 h, +0.62 (+0.56..+0.65), 393 | 6.64 h, +0.61 (+0.56..+0.64), 395 | 6.64 h, +0.61 (+0.56..+0.64), 395 | 6.64 h, +0.61 (+0.56..+0.64), 395 | 6.64 h, +0.61 (+0.57..+0.63), 396 |
| own_tube | 6.30 h, +0.25 (+0.25..+0.25), 371 | 6.30 h, +0.25 (+0.25..+0.26), 373 | 6.30 h, +0.25 (+0.25..+0.26), 374 | 6.30 h, +0.25 (+0.25..+0.26), 374 | 6.30 h, +0.26 (+0.25..+0.26), 376 |
| ownerkiln | 8.17 h, +0.61 (+0.61..+0.62), 330 | 8.17 h, +0.62 (+0.61..+0.63), 331 | 8.16 h, +0.62 (+0.61..+0.62), 331 | 8.17 h, +0.62 (+0.61..+0.62), 332 | 8.20 h, +0.63 (+0.63..+0.64), 343 |

### Firing cone04c: end time (h), cone offset mean over zones, relay on-edges per zone per firing (mean of three replicates; range of the cone offset in brackets)

| plant | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 | 8.97 h, +0.18 (+0.18..+0.18), 317 | 8.92 h, +0.18 (+0.18..+0.19), 384 | 8.93 h, +0.17 (+0.17..+0.18), 445 | 8.92 h, +0.18 (+0.18..+0.18), 491 | 8.93 h, +0.19 (+0.19..+0.19), 535 |
| size1h1z | 8.89 h, +0.15 (+0.14..+0.15), 371 | 8.89 h, +0.14 (+0.14..+0.15), 412 | 8.89 h, +0.15 (+0.14..+0.16), 476 | 8.88 h, +0.15 (+0.14..+0.16), 506 | 8.89 h, +0.15 (+0.15..+0.15), 534 |
| one_x1 | 9.05 h, +0.18 (+0.18..+0.18), 402 | 9.03 h, +0.18 (+0.17..+0.18), 446 | 9.02 h, +0.18 (+0.18..+0.18), 480 | 9.02 h, +0.18 (+0.17..+0.18), 511 | 9.02 h, +0.18 (+0.18..+0.18), 541 |
| size90min3z | 9.04 h, +0.24 (+0.23..+0.24), 395 | 9.00 h, +0.24 (+0.24..+0.24), 432 | 8.96 h, +0.23 (+0.23..+0.24), 483 | 8.96 h, +0.23 (+0.23..+0.24), 512 | 8.95 h, +0.23 (+0.23..+0.23), 537 |
| own_bare | 9.54 h, +0.65 (+0.64..+0.67), 423 | 9.48 h, +0.61 (+0.54..+0.65), 470 | 9.49 h, +0.64 (+0.64..+0.64), 509 | 9.49 h, +0.64 (+0.64..+0.64), 524 | 9.46 h, +0.63 (+0.61..+0.65), 565 |
| own_tube | 9.07 h, +0.25 (+0.25..+0.26), 399 | 9.07 h, +0.26 (+0.25..+0.26), 441 | 9.07 h, +0.26 (+0.25..+0.26), 478 | 9.08 h, +0.26 (+0.26..+0.26), 509 | 9.08 h, +0.26 (+0.25..+0.26), 538 |
| ownerkiln | 10.93 h, +0.53 (+0.51..+0.55), 379 | 10.95 h, +0.56 (+0.53..+0.58), 418 | 10.97 h, +0.58 (+0.57..+0.59), 443 | 10.98 h, +0.59 (+0.58..+0.59), 456 | 10.98 h, +0.57 (+0.56..+0.59), 465 |

### Firing cone6: end time (h), cone offset mean over zones, relay on-edges per zone per firing (mean of three replicates; range of the cone offset in brackets)

| plant | 10 s | 5 s | 2 s | 1 s | none |
|---|---|---|---|---|---|
| small20 | 6.87 h, +0.24 (+0.17..+0.31), 338 | 6.84 h, +0.24 (+0.15..+0.29), 387 | 6.84 h, +0.25 (+0.14..+0.32), 411 | 6.84 h, +0.25 (+0.14..+0.32), 411 | 6.84 h, +0.25 (+0.21..+0.29), 411 |
| size1h1z | 6.77 h, +0.12 (+0.10..+0.13), 387 | 6.77 h, +0.12 (+0.11..+0.12), 407 | 6.77 h, +0.12 (+0.11..+0.12), 407 | 6.77 h, +0.12 (+0.11..+0.12), 407 | 6.77 h, +0.12 (+0.12..+0.13), 407 |
| one_x1 | 6.83 h, +0.16 (+0.14..+0.17), 401 | 6.84 h, +0.16 (+0.15..+0.16), 403 | 6.84 h, +0.16 (+0.15..+0.16), 403 | 6.84 h, +0.16 (+0.15..+0.16), 403 | 6.83 h, +0.16 (+0.15..+0.16), 406 |
| size90min3z | 6.83 h, +0.32 (+0.31..+0.33), 410 | 6.83 h, +0.32 (+0.31..+0.33), 410 | 6.83 h, +0.32 (+0.31..+0.33), 410 | 6.83 h, +0.32 (+0.31..+0.33), 410 | 6.83 h, +0.34 (+0.33..+0.34), 410 |
| own_bare | 7.29 h, +1.36 (+1.05..+1.52), 417 | 7.29 h, +1.37 (+1.09..+1.52), 419 | 7.29 h, +1.37 (+1.09..+1.52), 419 | 7.29 h, +1.37 (+1.09..+1.52), 419 | 7.35 h, +1.49 (+1.47..+1.52), 425 |
| own_tube | 6.90 h, +0.41 (+0.40..+0.41), 392 | 6.90 h, +0.42 (+0.41..+0.42), 395 | 6.90 h, +0.41 (+0.41..+0.42), 396 | 6.90 h, +0.41 (+0.41..+0.42), 396 | 6.90 h, +0.41 (+0.39..+0.42), 398 |
| ownerkiln | 10.62 h, +1.79 (+1.77..+1.80), 336 | 10.60 h, +1.77 (+1.75..+1.81), 335 | 10.60 h, +1.77 (+1.74..+1.81), 336 | 10.57 h, +1.72 (+1.68..+1.76), 335 | 10.54 h, +1.64 (+1.63..+1.65), 350 |


## Recommendation (ranked; new setups only)

Nothing below touches an existing kiln: the heater window, the minimum on-time and the stored relay type of a configured kiln stay as they are, and no migration or silent rewrite is proposed.

1. Do not change any default yet; first re-rule the rows of Q4. A shorter minimum changes the end state of weak-zone, guard 4 and finish-short rows in `sim_realexec` (three rows between fault and finish, one row's end reason). Those rows are the safety-relevant part of any adoption, and each needs a decision (is the new end state the right one) before a default is written. This is a measurement finding, not a defect; the rows are marginal by construction.
2. If the owner wants it after item 1: SSR new setups default to a 2 s minimum on-time with the 60 s window and 2 s minimum off-time. At 90 C and 120 C the peak above the level falls from 14.0 / 17.7 C to 4.7 / 4.9 C on the small kiln, 8.9 / 8.6 to 2.0 / 1.8 C on the 1 h one-zone kiln, 7.7 / 7.4 to 1.7 / 1.4 C on the 90 minute three-zone, 9.6 / 9.2 to 2.9 / 2.7 C on the bare three-zone plant (all plants with SIMC gains and exact feedforward, 60 C/h; tables in Q1); 200 C control 15.5 to 2.2 C on the small kiln. Cone and end time are unchanged (Q5). SSR contact wear is zero (Q3). 1 s adds only 0.4 to 1.8 C more on small kilns (3.2 C on the small kiln at 120 C) and about 50 percent more edges (30 per hour of hold at 2 s, 39 to 48 at 1 s); a small-kiln owner with an SSR can enter 1 s by hand. "None" (exact rendering) is not a relay setting, it is a carry, and offers at most 1.8 C over 1 s.
3. Contactor and mercury new setups stay at 10 s. A 5 s minimum cuts the low-hold peak by a third to a half on small and bare kilns (14.0 to 9.4 C, 9.6 to 5.1 C) for 17 percent of contactor budget on a candled bisque (315 firings of cone 04 with a candle hold become 260 on the small kiln); it is the owner's call, the numbers are in Q3. Mercury wetted relays (1,000,000 rated) could take 5 s or 2 s on the same arithmetic but the table value is a typical order of magnitude only.
4. A new "relay type" question is not needed: the setup wizard already asks the relay type per zone (`setup_wizard_page.html:2819-2831`, SSR default 0, Contactor, Mercury, stored as `relay_type`, `docs/RELAY_LIFE_BUDGET.md`). The setup default would be written when the wizard saves the answered type. Caution: 0 = SSR is also the migration default of every existing kiln that never answered (`ZONES_CFG_VERSION` 19 to 20), so `relay_type` alone must never switch an existing kiln; only the wizard's own save for a new setup may write a shorter minimum on-time, and only after the user chose SSR in that run.
5. What a build would need (not built here): the floor is a constant used in two places (`heater_output.c:79-81` and `:128`, `heater_output.h:49`), the zones page input starts at 10000 (`zones_page.html:1725-1726`), and the window rule is `3 x max(min_on, 10 s)` (`zones_config_accessors.h:393-422`). A per-type floor (SSR 1 s) is a firmware change plus a zones page and wizard change; nothing like it exists in this study.
6. Large kilns with a tube thermocouple (the owner's kiln) gain at most 1.7 C at the low holds (`one_x1`, `one_x2`, `own_tube`): there is no case for changing them, and the bare-thermocouple entry overshoot (2.8 to 5.7 C on `own_bare` with an exact heater) is the loop's, LOWHOLD-ENTRY, not the minimum's.

## Limits of the evidence

- Simulation only: no kiln, no relay measurements; the wear counts are edges of the commanded relay state per firing in a mirror loop, not measured contact cycles; the contact rating is a typical order of magnitude.
- The hold and firing rows use the mirror loop (`sim_firing_eval`), which has no real-executor dwell logic (arrival-gated holds are modelled, weak-zone release is off, no guards). Only Q4 uses the real executor and its pinned rows (a handful of weak or marginal plants, fixed gains).
- Gains are SIMC on the exact linearisation at the hold level with exact feedforward, more favourable than a stored real tune; the `ownerkiln` plant could not be linearised and ran on the bootstrap PI without a model, so its rows differ in kind (and are the rows that went the wrong way).
- "True temperature" is the plant's element node, not the ware; the ware sees much less ripple than either the element or a bare thermocouple.
- One hold per cell, 2 h long, three replicates that differ only by a 0.5 C start shift (window phases and noise); a replicate range of the 10 s firing cone offset is 0.002 to 0.48 cone across plants. No stronger statistical claim is made.
- The exact rendering ("none") is a harness mode (duty x window rounded to the 1 s tick with the remainder carried), not an implementable relay setting at 1 s resolution beyond the 1 s row.
- Autotune (`sim_at_e3q`, `sim_autotune_m1`) and `sim_tube_study` were not run at 2 s and 1 s.

## Not done

- Q4 for the autotune engines (`sim_at_e3q`, `sim_autotune_m1`, `sim_tube_study`) and for the real executor at 5 s.
- The `ownerkiln` rows with stored (model-based) gains instead of the bootstrap PI; the worsening at short minimum on-times in those rows is unexplained.
- Real-kiln measurement of the relay count per candled firing and of the hold with a short minimum on a mechanical contactor.
- The decision on the four verdict rows of Q4 and any firmware change (floor per relay type, zones page, wizard save).
