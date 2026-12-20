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
  is `tau_eff * slope`, clamped to +/-60 C. `tau_eff` = min(the setting, a cap that
  falls with the measured temperature): 60 s up to 600 C, 31 s at 900 C, 20 s at
  1100 C, 15 s from 1250 C, linear between (`tc_lag_comp_effective_tau_s`). A real
  tube lags less when hot, so a setting above the cap is used at the cap value; a
  setting below it is used as set. The cap moving with temperature never resets the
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
on from a 1200 C hold, seconds until trip). The lead is capped by temperature like the
ESP's (same `tc_lag_comp.c`), and the simulated tube lags along the same curve, so at
1250 C every setting and tube gives the same row:

| tau true (cold) | tau set | true crosses | raw trip | compensated trip |
|---|---|---|---|---|
| 60, 180 or 300 | any (30..450) | 509.7 | 524.9 | 509.8 |

(Before the cap, with a fixed-lag tube: raw 570.4 / 690.5 / 797.9 and compensated 509.2 /
513.8 / 533.6 for a correct setting of 60 / 180 / 300 s.) `test_tc_sheath_cap_pin` pins the
Pico lead: with 0x010B = 60 a ramp from a hold gives the 60 s lead at 450-550 C and the 15 s
lead above 1250 C.

An over-set tau trips early (safe side); an under-set tau still trips sooner than raw.

## Simulation (`App/test/test_tc_lag_sim.c`)

The sim plants use fixed lags (plain constants, never the production function); the heavy-tube row uses a fixed table 93 / 43 / 28 / 21 s at 600 / 900 / 1100 / 1250 C. A setting above 60 s only strengthens the hot lead and never acts as more than 60 s.

Ramp tracking error at 300 C/h, in C (mean absolute error after settling):

| true tau when cold (s) | uncompensated | tau correct | tau 50% low | tau 50% high |
|---|---|---|---|---|
| 60 | 4.39 | 0.74 | 1.91 | 0.74 |
| 180 | 4.39 | 0.74 | 0.74 | 0.74 |
| 300 | 4.39 | 0.74 | 0.74 | 0.74 |

(Rows 180 and 300 equal the 60 s row: above 60 s both the tube model and the setting are capped at 60 s up to 600 C. "50% high" of 60 s is 90 s, also capped to 60 s.)
Spike input gives a 0.90 C error with 0 resets. A dropout gives 4.79 C
compensated vs 5.86 C uncompensated (setting 180 s, 300 C/h).

Guard 5 trip time with a stuck-on relay, in s. The true crossing is at 509 s; at 1250 C the cap is 15 s, so every row is the same:

| true tau when cold (s) | raw only | tau correct | tau 0.5x | tau 1.5x |
|---|---|---|---|---|
| 60, 180, 300 | 523 | 508 | 508 | 508 |

An over-estimated tau trips early, which is safe. An under-estimated tau still trips earlier than raw.

## Config migration

Zones config v27 stores the tau in the old v26 padding. It is the first D1 step,
`zones_cfg_step_v26_to_v27`, and it writes tau 0. The D2 floor
`ZONES_CFG_MIGRATION_EXPIRY_FLOOR = ZONES_CFG_VERSION - 8` means v1..v18 blobs are
now refused as too old (`docs/CONFIG_MIGRATION_CHAIN.md` sec 4.2), not migrated.
