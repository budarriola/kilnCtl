# firstheat study (2026-12-20, measurement only; AUZ-01)

Not applied to production. `firstheat_proto.patch.txt` (git apply on origin/dev, plus the owner presets of the attime package for `KILN_E3Q_SET=owner`)
adds a host-only first-heat throttle to `boot_pi_cap_duty` and env knobs to `sim_autotune_e3q.c`:
`KILN_FH_RULE` 0 off | 1 duty scale | 2 on-seconds budget, `KILN_FH_RREF` (C/min gate, default 13; study used 20), `KILN_FH_RISE` (C),
`KILN_FH_ROUND` (s), `KILN_FH_PERR` / `KILN_FH_SERR` (wizard power / size error factors), `KILN_FH_CUR` (power from measured current),
`KILN_FH_PABSENT` (wizard values absent), `KILN_FH_PRINT`. The expected rate is the sim's true full-power reading rate (300..360 s) times the error factors:
an ORACLE for what a wizard that knew the kiln size would give. `drive.py` / `summ.py` run the built exe over seeds and tabulate aborts.
Build: `build_host_tests.ps1 -Only sim_autotune_e3q -OutDir <dir>` (set `KILN_E3Q_ONLY=small_tau15 KILN_E3Q_SEEDS=1 KILN_E3Q_FIRE=0` so the build's own run is short).
Findings are in the coordinator report of this package; the wizard stores NO chamber size (see report).

## Record (closed 2026-12-20, coordinator ruling: NO BUILD, AUZ-01 stays)

### What the wizard stores (phase 1)
No chamber size or volume is stored anywhere (the owner's 23 x 29 in came from chat). Power fields, all optional: Pico `mains_voltage_v` (0x030E, unset = NaN),
Pico `max_expected_power_w` (0x0319, whole kiln, "cosmetic", Pico cache only), per-zone `coil_power_w` (0 = equal share, 0.1..1e5 W). `max_temp_c` (0 = not set, start refused),
`max_ramp_c_per_hr` (0 = never configured), `tc_sheath_tau_s` (0..600 s). The autotune reads only max_temp_c and tc_sheath_tau_s. Power alone cannot give a rate (rate = power / mass).
Production heater timing: HEATER_MIN_ON_MS_FLOOR 10000 ms, default min on 10 s, window 60 s, for relay and SSR zones alike (heater_output.h:49,84,85), so the smallest first pulse is 10 s.

### Phase 1: rate-gated on-seconds budget (oracle rate, needs a size the wizard lacks)
7 small presets x 10 seeds: baseline 59 of 70 abort (the earlier "70 of 70" is not reproduced; this harness measures 59 of 70). Gate R > 20 C/min, budget until k' (C2): 27 of 70 (round 60/120/240 s: 32/27/27). Duty scale (C1): 65 or 58 of 70 (the 10 s min on-time floor). Big and owner presets (R 4-14 C/min) bit-identical by construction.
Sim full-power rates (C/min): owner_real 6.2, fast 7.1, slow 5.2; big 4.4-12.4; size_90min_3z 14.2; tau60_pwr0p7 27; tau30_pwr0p7 52; size_20min_1z 54; tau60_pwr1p5 58; tau30_b50 73; tau30_pwr1p5 110; tau15 133. Wrong wizard values by 2x: 28-30 of 70 aborts; power absent: 59 (= today).

### Phase 1b: probe pulse (one 10 s pulse, watch W s for a rise of X C, fast = C2 budget, slow = today)
Classification (5 seeds, all zones; the sim presets carry a 60 s tube lag; f = fast):
| W / X | small presets and size_20min_1z | size_90min_3z (14 C/min) | big, asym, hold, size_3h/6h | owner x3 |
|---|---|---|---|---|
| 30 or 60, any X (tubed or untubed) | none fast | slow | slow | slow |
| 120 / 2.0 (also with 0.6 C p-p noise, also untubed) | all fast | slow | all slow | all slow (15 of 15) |
| 120 / 1.0 | all fast | fast | slow | all slow |
| 120 / 1.0 with 0.6 C p-p noise | all fast | fast | asym_unc_power70 5 of 15 fast | all slow |
| 120 / 0.5 with 0.6 C p-p noise | all fast | fast | 9-10 of 15 fast | owner_real_fast 10 of 15 fast |
The pulse rise peaks about 110-125 s after the pulse (not a tube effect: untubed behaves the same); owner_real bottom zone reaches +0.7 C at W=120 (X=2.0 is about 3x margin). A declared tube above 60 s is untested.
Small-run aborts at W120 X2.0 (of 5 seeds; baseline 5 each, g3 on five presets): tau15 0, tau15_b20 2, tau30_b50 3, tau30_pwr0p7 4, tau30_pwr1p5 0, tau60_pwr0p7 4, tau60_pwr1p5 0; remaining aborts are guard 1 / guard 2. Bring-up overshoot of finishing runs 3-10 C (47 C before).
Newly finished runs, cone (hottest zone) M1 vs oracle: tau15 +0.47/+0.24 (excess +0.45), b20 +0.49/+0.29 (+0.21), tau30_b50 +0.28/+0.29 (+0.11), tau30_pwr0p7 +0.42/+0.21 (+0.21), tau30_pwr1p5 +0.50/+0.31 (+0.35), tau60_pwr0p7 +0.12/+0.20, tau60_pwr1p5 +0.43/+0.25 (+0.28). Closed-loop over M1/ORACLE C: tau15 6.34/3.71, b20 7.36/4.21, pwr0p7 5.63/2.39, pwr1p5 5.26/2.34. Pooled M1-ORACLE overshoot +0.573 C (gate 0.30; was +0.137).
Slow-path cost (probe vs today, 5 seeds): autotune hours +0.24 big_uncoupled, +0.32 big_uneven_power70, +0.44 big_underpowered_top, +0.50 big_coupling_strong, +0.74 size_6h_3z, -0.70 size_3h_3z_b20; owner_real -0.10, fast +0.10, slow -0.23 h. Per-seed over-fire up to +1.3 C (big_dead_time_x2 seed 3 2.61 to 3.89), means 0.0 to +0.2 C. Kp/Ti pairing not done. A slow kiln called fast (size_90min_3z at X=1.0): +0.12 h, over-fire unchanged.
Combined with ramp 300 C/h and test fraction 0.70 (3 seeds): small presets 3 of 3 abort to 0 of 3 (tau15, tau15_b20, tau30_pwr1p5, tau30); owner aborts unchanged by the probe.

### Ruling (2026-12-20, coordinator): no build
The probe separates the kilns only at W 120 s / X 2.0 C (about 3x margin on the owner's bottom zone, tube above 60 s untested), about 37 percent of the small runs still abort, newly finished runs fire up to +0.45 cone over the oracle (band 0.35), and unchanged slow-path behaviour could not be shown (5 to 40 min time shifts either way). The real amplitude of a 10 s pulse on a small kiln is unknown without hardware.
Reopen with data from a real small kiln, or an owner decision to add a wizard question (kiln size or fast/slow).
