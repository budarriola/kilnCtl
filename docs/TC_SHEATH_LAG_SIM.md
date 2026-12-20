# TC sheath lag compensation: setting and simulation

A thermocouple inside a protection tube (sheath) reads late: roughly a first-order
lag with time constant `tau`. During a ramp it reads low by about `rate * tau`, so
the controller overshoots on holds and the over-temperature guard trips late.

## Setting

| Field | Where | Range | Default |
|---|---|---|---|
| `tc_sheath_tau_s` (uint16, s) | per zone, `zones_cfg_t` v27, next to `cal_offset_c`; form key `z%u_sheath_tau` | 0..600 | 0 = off |

- 0 is byte-identical to the firmware before this setting: the estimator is not run.
- Order: the calibration offset is applied first, then the lag lead.
- Estimator (`App/drivers/control/tc_lag_comp.[ch]`, reusable API): two cascaded
  low-pass stages with `tf = clamp(tau_eff/4, 5, 60)` s estimate the slope; the lead
  is `tau_eff * slope`, clamped to +/-60 C. `tau_eff` = min(60, setting,
  cap(T) x clamp(setting / 60, 1, 1.5)) with cap(T) falling with the measured temperature: 60 s up to 600 C, 31 s at 900 C, 20 s at
  1100 C, 15 s from 1250 C, linear between (`tc_lag_comp_effective_tau_s`). A real
  tube lags less when hot, so a setting up to 60 s is used as set or at the cap value; from 60 to 90 s the hot
  lead scales with the setting and 90 s and above all act as 90 s (46.5 s at 900 C, 22.5 s at 1250 C). The cap moving with temperature never resets the
  filter; only changing the setting does. A one-tick glitch is held, not
  differentiated. The state resets on a sample gap > 5 s, on a tau change, and on
  an invalid reading.
- The control loop uses the compensated value. `GET /api/status` reports the
  applied lead as `tc_lag_corr_c`.
- Wizard step 3 and `/settings/zones` take the value; client bounds are pinned
  to the parser by `tools/PcTools/tests/test_sheath_tau_client_bounds.py`. The
  wizard says the lag is configured, never that it was verified.

## Safety treatment

Each guard uses whichever of raw and compensated is more conservative for that guard:

- guard 5 (over-temperature): `raw + max(0, lead)`. A negative lead (cooling)
  never delays a trip.
- guards 1/2 (no heat rise): the smaller rise of raw and compensated.
- guard 3 (runaway rise): the larger rise of raw and compensated.
- The Pico safety processor has its own tau (next section).

## Pico safety TC (`tc_sheath_tau_s`, SET_PARAM 0x010B)

- Param `0x010B` (commissioning id 267), u16 seconds, 0..600, default 0 = off.
  SET_PARAM refuses out-of-range values (A5). Stored next to `tc_offset_c` in the
  Pico config record (reserved bytes, offset 240); an unpack above 600 reads 0.
  No kilnlink protocol bump: it rides the generic SET_PARAM path.
- ESP mirror: `safety_cfg_store` v8 (69 rows, 0x010B last); v7 blobs migrate by
  param id with 0x010B unset. Backup, PcTools config_convert and the HR-02
  running-mode gate are generic and cover it.
- `thermo_task` runs the same estimator (`tc_lag_comp.c`, compiled by path) and
  publishes `tc_lead_c`; `safety_core` passes 0 for a borrowed or stale reading.
- S1/S2 (absolute ceiling, trip and clear-refuse) use `raw + max(0, lead)`.
  S8 (rate), S11, S12 and TC disagreement stay raw.
- Setup wizard step 7 asks bare or tubed: bare writes 0, tubed defaults to 60 s
  (editable, 1..600).

Pico S1 sim (`SaftyFW/test/test_thermo_task_faults.c`, abs_max 1250 C, relay stuck
on from a 1200 C hold, seconds until trip). The tube is a fixed-lag plant (plain constants, never the
production function), the lead is capped by temperature like the ESP's (same `tc_lag_comp.c`; effective
tau = min(60, setting, cap(T) x clamp(setting / 60, 1, 1.5)), so 90 s and above act as 90 s). The heavy
tube is the fixed table 93 / 43 / 28 / 21 s at 600 / 900 / 1100 / 1250 C (17 mm OD / 2.5 mm wall / 8 AWG):

| tube (fixed lag) | setting | true crosses | raw trip | compensated trip | true T at raw / comp trip (C) |
|---|---|---|---|---|---|
| 60 s | 60 | 509.7 | 570.4 | 555.4 | 1255.4 / 1254.1 |
| 300 s | 300 (acts as 90) | 509.7 | 797.9 | 775.3 | 1274.7 / 1272.9 |
| heavy table | 60 | 509.7 | 531.0 | 515.8 | 1251.9 / 1250.6 |
| heavy table | 90 | 509.7 | 531.0 | 508.1 | 1251.9 / 1249.9 |

The compensated trip is never later than the raw trip. A tube that lags more than the capped lead when hot
is only partly compensated; a setting of 90 recovers more than 60 (heavy tube: trips 7.7 s earlier).
`test_tc_sheath_cap_pin` pins the Pico lead: with 0x010B = 60 a ramp from a hold gives the 60 s lead at
450-550 C and the 15 s lead above 1250 C; 90 and 240 give the 22.5 s lead above 1250 C.

An over-set tau trips early (safe side); an under-set tau still trips sooner than raw.

## Simulation (`App/test/test_tc_lag_sim.c`)

The sim plants use fixed lags (plain constants, never the production function). The heavy-tube row uses the
fixed table above. Settings: 0 bare, 60 tube, 90 heavy tube; settings above 90 act as 90.

Ramp tracking error at 300 C/h, in C (maximum absolute true-temperature error after the first 30 min, ramp to 1000 C):

| true tau (s) | uncompensated | setting = tau | setting 0.5x | setting 1.5x |
|---|---|---|---|---|
| 60 | 4.41 | 2.25 | 2.25 | 1.17 |
| 180 | 14.82 | 11.24 | 11.24 | 11.24 |
| 300 | 30.83 | 21.31 | 21.31 | 21.31 |

For the 60 s plant the compensated worst error sits at the end of the ramp (true 1001 C, where the lead is
capped to about 25 s), while the uncompensated worst error is at 798 C; the cut is therefore about half (0.51), not
the 70 % an uncapped 60 s lead gives. Rows 180 and 300: settings of 90 and above all act as 90 s, so the three setting
columns are equal and only part of the lag is removed (0.76 and 0.69 of uncompensated).
Spike input gives no extra error with 0 resets. A dropout (tau 180, 300 C/h) gives 11.24 C compensated vs 17.69 C
uncompensated.

Guard 5 trip time with a stuck-on relay, in s (fixed-lag plants; the true crossing is at 509 s):

| plant | setting | raw only | compensated | true T at raw / comp trip (C) |
|---|---|---|---|---|
| matched 15 s tube | 15 | 523 | 508 | 1251.3 / 1249.9 |
| 15 s tube | 7.5 (0.5x) | 523 | 516 | 1251.3 / 1250.7 |
| 15 s tube | 22.5 (1.5x) | 523 | 508 | 1251.3 / 1249.9 |
| 60 s tube | 60 | 569 | 554 | 1255.4 / 1254.1 |
| 300 s tube | 300 (acts as 90) | 797 | 774 | 1274.8 / 1272.9 |
| heavy table | 60 | 529 | 514 | 1251.8 / 1250.5 |
| heavy table | 90 | 529 | 506 | 1251.8 / 1249.8 |

An over-estimated tau trips early, which is safe. An under-estimated tau still trips earlier than raw.

## Config migration

Zones config v27 stores the tau in the old v26 padding. It is the first D1 step,
`zones_cfg_step_v26_to_v27`, and it writes tau 0. The D2 floor
`ZONES_CFG_MIGRATION_EXPIRY_FLOOR = ZONES_CFG_VERSION - 8` means v1..v18 blobs are
now refused as too old (`docs/CONFIG_MIGRATION_CHAIN.md` sec 4.2), not migrated.
