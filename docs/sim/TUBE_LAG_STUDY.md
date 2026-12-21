# Thermocouple protection tube lag: guards, autotune and firing (host-sim study, 2026-12-19)

Scope: the owner kiln (23 in x 29 in, 3 zones, about 1300 C, 240 V elements at 13 / 15.2 / 15.5 A, type K TCs in ceramic tubes,
`tc_sheath_tau_s = 60` set by the wizard). The tables in sections 1-6 are a measurement only (no production source changed); section 7 records the change that followed (the lead's tau is capped by temperature).
The harness is `firmware/KilnFW/App/test/sim_tube_study.c` (target `sim_tube_study`). The commands that reproduce each table are in
section 6. Unless a row says otherwise, the firmware side is real code:
- the all-zones engine and the bootstrap PI;
- pid / heater_output / feed-forward (`sim_firing_eval`);
- `tc_lag_comp.c`;
- `thermal_guard.c`, using the E3Q mirror inputs;
- SaftyFW `safety_guards.c` (S1/S2/S3/S8).

**Correction 2026-12-20 (simtubefix).** The cone results of the first version of this study (cone 6 about +1 cone, cone 10 about +1.1 cone
over) were an artifact of how the study built the schedule and scored it, not a plant or control effect. Sections 1.4, 1.5, 5, 6, 7 and 8 are rewritten with the fixed
schedules and scoring (see 1.5); the other sections are unchanged measurements. Guard 4 trips in a programmed cool are a known open firmware item, not a tube effect (section 8).

Calibrated rehearsal preset for the real kiln (fitted to the 2026-12-19 cold trace, fast / nominal / slow loss variants, autotune and firing rehearsal): `docs/sim/OWNER_REAL_PRESET.md`.

Configurations: **bare** (no tube), **tube tau 0** (tube, no lag compensation), **tube tau 60** (the owner's setting),
**tube tau(T)** (a two-point radiative schedule, see 4), **fixed60 plant** (the old big preset: a 120 s delay plus a fixed 60 s tip).

## 1. Tables

### 1.1 Tube time constant against temperature (Part 1)

The two-stage tube is the wall plus the wires/bead. Radiation and conduction are evaluated at the local temperature.
- `tau_eff` is the sum of the two stage time constants.
- "63 % step" and "ramp lag" are simulated through the plant's own sensor pipeline.

| T (C) | owner preset: 13 mm OD / 2 mm wall / 2.0 mm wires (s) | 10 mm / 1.5 mm / 14 AWG (s) | 13 mm / 2 mm / 8 AWG (s) | 17 mm / 2.5 mm / 8 AWG (s) |
|---|---|---|---|---|
| 20 | 476 | 350 | 549 | 685 |
| 50 | 437 | 322 | 502 | 625 |
| 120 | 345 | 255 | 396 | 490 |
| 300 | 177 | 132 | 205 | 249 |
| 600 | 66 | 50 | 78 | 93 |
| 900 | 31 | 23 | 37 | 43 |
| 1100 | 20 | 15 | 24 | 28 |
| 1250 | 15 | 12 | 18 | 21 |

The hypothesis holds: the lag is several minutes cold and 15-20 s at the peak. A fixed 60 s is 7x too short at 50 C and 3-4x
too long above 1100 C. The simulated 63 % step and the 100 C/h ramp lag agree with `tau_eff` within 5 %.

### 1.2 Calibration against the owner kiln's first bring-up

| quantity | real kiln | sim (owner preset, tube, tau 0) | sim (tube, tau 60) |
|---|---|---|---|
| first response, own relay on to +1 C, top / mid / bot (s) | 137 / 141 / 227 | 146 / 140 / 152 | 117 / 102 / 118 (on the compensated reading; raw 146 / 140 / 152) |
| bootstrap duty in the first 25 min | 0.17-0.31 | 0.13-0.15 (mean) | 0.13-0.14 |
| reading at 25 min (C) | ~45 | 38-40 (setpoint 46.3) | 37-38 |
| guard 3 false trip | ~25 min: heat off 160 s, +4.2 C, 1.41 C/min | 27 min (1621 s), zone bot: heat off 160 s, +4.0 C, 1.09 C/min | none in the first hour; 2 later (G1, see 1.3) |

Preset values:
- c_tot 22000 J/C per zone.
- Sensor bias 0.6 / 0.833 / 0.833 (bot / mid / top).
- Tube 13 / 2 mm, rho 2800, eps 0.7, wires 2.0 mm.
- Transport 20 s, tip 5 s.

The 227 s bottom response is not reproduced. A bottom bias below 0.6 slows it further but breaks the relay phase's symmetry
(see section 5).

### 1.3 All-zones autotune (Part 2/3a)

| config | result | T_test (C) | first Kp bot / mid / top (1/(450 k')) | k' x1e3 bot / mid / top | bring-up false trips (count mode) | relay h on the engine's reading / on raw (C) |
|---|---|---|---|---|---|---|
| bare, tau 0 | FAIL: relay guard "only 22.0 C swing (need 26.0)" | 1105 | 0.0147 / 0.0145 / 0.0174 | 151 / 153 / 127 | 0 | 13.0 / 13.0 |
| tube, tau 0 | DONE (four settled cycles) | 1105 | 0.0169 / 0.0164 / 0.0184 | 132 / 135 / 121 | 1 (G3 at 27 min) | 6.3 / 6.3 |
| **tube, tau 60** | **FAIL: relay guard "only 22.2 C swing (need 40.0)"** | 1105 | 0.0160 / 0.0157 / 0.0181 | 139 / 142 / 123 | **2 (G1 "rose -13 C in 5 min", top zone, engine CLIMB at 9.4 h and 9.7 h)** | **20.0 / 6.4** |
| tube, tau(T) uncapped | FAIL: relay guard "only 18.6 C swing (need 24.9)" | 1105 | 0.0159 / 0.0163 / 0.0173 | 140 / 136 / 128 | 3 (G3 from 29 min) | 12.4 / 6.3 |
| fixed60 plant, tau 0 | DONE | 1105 | 0.0165 / 0.0171 / 0.0177 | 135 / 130 / 126 | 15 (G3 from 14 min) | 2.0 / 2.0 |
| prototype: tube tau 60, engine fed raw (`KILN_TUBE_AT_RAW=1`) | DONE | 1105 | same | same | 2 (same G1) | 6.4 used |
| prototype: tube tau(T) capped at 60 s, engine fed raw | DONE | 1105 | 0.0160 / 0.0157 / 0.0181 | 139 / 142 / 123 | **0** | 6.4 used |

Identification at T_test, tube (tau 0, and identical with the engine fed raw under tau 60 / tau(T)):

| zone | K id / true (C) | L id / true (s) | Kp id / oracle | Ti id / oracle (s) | tube tau_eff at T_test |
|---|---|---|---|---|---|
| bot | 2199 / 2198 | 19 / 34 | 0.0153 / 0.0257 | 245 / 294 | 20 s (cold 437 s, peak 15 s) |
| mid | 2184 / 2180 | 17 / 34 | 0.0154 / 0.0259 | 245 / 294 | 20 s |
| top | 1863 / 1859 | 15 / 34 | 0.0180 / 0.0304 | 245 / 294 | 20 s |

K is exact. L is about half the truth, which includes the 20 s tube and 25 s of transport/tip. Kp is 60 % of the oracle, so it errs conservative.

Bootstrap bias (3e):
- The tube lowers k' by 13 / 12 / 5 % (bot / mid / top) against bare, so the first Kp is 15 / 13 / 6 % higher. Every value stays under
  the cold cap 0.0195.
- tau 60 measures k' and the first response on the compensated reading. That brings k' within 8 % of bare and cuts the
  measured first response by 20-35 %.

### 1.4 False trips in firings (Part 2a, count mode: logged, cleared, the firing goes on)

Schedules (the cone schedules of 1.5; the heating part is the same in both arms):
- 06 and 10: candle at 80 C/h to 120 C, hold 1 h. 04 and 6: no candle.
- Then the fast rate (06 150, 04 300, 6 150, 10 100 C/h) to peak - 100 C, 60 C/h to the peak.
- Arm "hold 0": peak = the cone chart temperature, no hold, the schedule ENDS (free cool, heat off). Arm "hold 10": 10 min hold, peak designed so the
  forecast F is 1 at the end of the hold (1.5). No programmed cool in either (`KILN_TUBE_COOL_C_PER_H=r` appends one; the fault runs of 1.8 keep their old 500 C/h cool explicitly).

False trips while heating, the same in both arms (run 2026-12-20, `KILN_TUBE_PART=all`; the last column is the max raw + lead over the run, hold 0 / hold 10 arm, cone 10):

| config | 06 | 04 | 6 | 10 | max raw+lead (C), cone 10 |
|---|---|---|---|---|---|
| bare, tau 0 | 0 | 0 | 0 | 0 | 1289 / 1283 |
| tube, tau 0 | G3 x4 | 0 | G3 x1 | G3 x4 | 1287 / 1281 |
| tube, tau 60 (production cap) | G3 x2 | 0 | 0 | G3 x2 | 1291 / 1285 |
| tube, tau(T) uncapped (engine on raw) | G3 x13 | 0 | G3 x1 | G3 x12 | 1290 / 1285 |
| tube, tau(T) capped 60 (engine on raw) | G3 x4 | 0 | 0 | G3 x4 | 1291 / 1284 |
| fixed60 plant, tau 0 | G3 x16 | 0 | 0 | G3 x16 | 1285 / 1278 |

The "tau 60" row is the production path with the cap of section 7 (the older table of this section was the fixed-tau lead: G5 x32-44 and Pico S1 x8-10 at the end of
the cone 10 peak hold, max raw+lead 1307-1308 C; that result is the "before" of section 7).

Notes:
- Every G3 trip is in the first 0.1-0.4 h: the bring-up or the candle, heat held off 160 s, +3.7 to +8.4 C.
- The old schedule's programmed 500 C/h cool added G4 drift trips in every configuration, bare included: the kiln cannot cool that fast and drifts above the
  setpoint (section 8). It is no longer in the cone schedules; with `KILN_TUBE_COOL_C_PER_H=500` the run is cut 60 min after the end of the hold and counts
  G4 x6 per row (bare, tube tau 0, tube tau 60, all four cones).
- No trips from S2, S8 (33.3 C/min), S3, G2, G7 frozen or G8 cross-zone (150 C / 1800 s) in any run.

### 1.5 Cone result per zone (Part 3b; equivalent-cone offset on the witness heat-work scale, scored at the END OF THE HOLD)

Why the first version over-fired by about +1 cone: it built the schedule with the cone CHART temperature (which assumes no hold) PLUS a 600 s hold (which really
lasted 810-1025 s on the tubed configurations, because the production arrival gate waits for every zone within 3 C), so the firing was about one cone hotter by
construction. It also integrated heat work over the whole run including the programmed cooling tail against a 60 C/h no-hold reference, and scored only the S node.
The project's other sims stop at the end of the hold (`sim_witness.c`; peak designed for F = 1) and `WITNESS_CONE.md` says the cool is not counted. A re-run of
the old production loop with hold 0 and the cool not scored gave -0.07 to +0.11 cone, which the tables below reproduce.

Schedules and scoring now:
- Arm **hold 0** (the default): ramps as in 1.4, peak = the chart temperature, hold 0, the schedule ends and the kiln cools freely with heat off.
- Arm **hold 10** (witness segment: the peak hold is the witness segment through `hold_clock_wait_tick`; **hold 10 plain** is the same schedule on a non-witness segment, the control): 10 min hold; the peak is designed the way `sim_witness` does it (`design_peak`: the model forecast F of the cone at the end of
  the plan = 1; copied from `sim_witness.c` plan_segs / forecast_end_f / design_peak, which are static there), e.g. cone 10 at 1276.2 C instead of 1285.0 C.
- The offset is the heat work up to the end of the hold (the moment the controller ends the firing, or would start the cool), against the 60 C/h reference. The
  **cooling tail** is its own column: the extra cones accumulated in the 60 min after, heat off.
- Four nodes: S (true field, the tip node), the measured reading, @C (the cone node: a 120 s lag of the mean of element and load, as `sim_witness` builds it,
  computed in the study from plant state, no plant change) and @L (the load node).
- Hold (s) = from the setpoint reaching the peak to the end. "S 60 s mean over peak" = the max over zones of the 60 s mean of S above the programmed peak (the SSR-window
  ripple of 13-17 C peak to peak is printed separately; it is not an overshoot). Target: within 0.35 cone, over-fire and under-fire both. The 0.35 band is checked on node S only; @C and @L differ by the observer-node offset and are not a statement about witness cones.

Offsets in cones, bottom / middle / top zone (run 2026-12-20, `KILN_TUBE_PART=all`, owner preset):

| config | cone | arm | peak (C) | S true field | measured reading | @C | @L | cooling tail S, 60 min | hold (s) | S 60 s mean over peak (C) | ripple p2p (C) |
|---|---|---|---|---|---|---|---|---|---|---|---|
| bare, tau 0 | 06 | hold 0 | 997.8 | -0.05 / -0.03 / -0.04 | -0.06 / -0.04 / -0.05 | -0.24 / -0.45 / -0.45 | -0.61 / -0.82 / -0.82 | +0.05 / +0.03 / +0.03 | 0 | -1.3 | 16.9 |
| bare, tau 0 | 06 | hold 10 (witness segment, B2) | 992.0 | +0.02 / +0.03 / +0.02 | +0.01 / +0.02 / +0.01 | -0.14 / -0.34 / -0.34 | -0.50 / -0.70 / -0.70 | +0.03 / +0.02 / +0.02 | 599 | +1.2 | 16.7 |
| bare, tau 0 | 06 | hold 10 plain (control: all-zones hold clock, as before B2) | 992.0 | +0.09 / +0.10 / +0.09 | +0.08 / +0.09 / +0.08 | -0.02 / -0.22 / -0.22 | -0.38 / -0.58 / -0.58 | +0.02 / +0.02 / +0.02 | 843 | +1.5 | 16.7 |
| bare, tau 0 | 04 | hold 0 | 1062.8 | -0.02 / -0.01 / -0.02 | -0.03 / -0.02 / -0.03 | -0.17 / -0.34 / -0.33 | -0.46 / -0.62 / -0.62 | +0.03 / +0.02 / +0.02 | 0 | -1.1 | 16.1 |
| bare, tau 0 | 04 | hold 10 (witness segment, B2) | 1056.8 | +0.02 / +0.04 / +0.02 | +0.01 / +0.03 / +0.01 | -0.11 / -0.26 / -0.27 | -0.39 / -0.54 / -0.55 | +0.03 / +0.02 / +0.02 | 599 | +1.3 | 16.8 |
| bare, tau 0 | 04 | hold 10 plain (control: all-zones hold clock, as before B2) | 1056.8 | +0.14 / +0.15 / +0.13 | +0.13 / +0.14 / +0.12 | -0.00 / -0.15 / -0.16 | -0.28 / -0.43 / -0.44 | +0.02 / +0.02 / +0.02 | 905 | +1.3 | 16.8 |
| bare, tau 0 | 6 | hold 0 | 1222.2 | +0.09 / +0.10 / +0.09 | +0.06 / +0.07 / +0.06 | -0.09 / -0.26 / -0.26 | -0.39 / -0.55 / -0.55 | +0.16 / +0.12 / +0.12 | 0 | -0.9 | 14.4 |
| bare, tau 0 | 6 | hold 10 (witness segment, B2) | 1212.8 | +0.01 / +0.02 / +0.01 | -0.00 / -0.00 / -0.00 | -0.11 / -0.28 / -0.27 | -0.41 / -0.57 / -0.56 | +0.12 / +0.09 / +0.09 | 599 | +0.5 | 16.0 |
| bare, tau 0 | 6 | hold 10 plain (control: all-zones hold clock, as before B2) | 1212.8 | +0.27 / +0.28 / +0.26 | +0.25 / +0.26 / +0.25 | +0.03 / -0.15 / -0.14 | -0.28 / -0.43 / -0.43 | +0.11 / +0.08 / +0.09 | 950 | +0.9 | 16.0 |
| bare, tau 0 | 10 | hold 0 | 1285.0 | +0.08 / +0.09 / +0.07 | +0.05 / +0.06 / +0.04 | -0.14 / -0.37 / -0.36 | -0.55 / -0.77 / -0.77 | +0.13 / +0.10 / +0.10 | 0 | -0.9 | 12.3 |
| bare, tau 0 | 10 | hold 10 (witness segment, B2) | 1276.2 | +0.01 / +0.02 / +0.01 | -0.00 / -0.00 / -0.01 | -0.15 / -0.37 / -0.37 | -0.55 / -0.77 / -0.77 | +0.13 / +0.10 / +0.09 | 598 | +0.5 | 15.0 |
| bare, tau 0 | 10 | hold 10 plain (control: all-zones hold clock, as before B2) | 1276.2 | +0.31 / +0.31 / +0.30 | +0.29 / +0.30 / +0.29 | +0.00 / -0.21 / -0.21 | -0.40 / -0.61 / -0.61 | +0.10 / +0.07 / +0.07 | 925 | +0.6 | 15.0 |
| tube, tau 0 | 06 | hold 0 | 997.8 | -0.03 / -0.01 / -0.02 | -0.08 / -0.07 / -0.07 | -0.22 / -0.43 / -0.43 | -0.59 / -0.80 / -0.80 | +0.05 / +0.03 / +0.04 | 0 | -0.6 | 16.9 |
| tube, tau 0 | 06 | hold 10 (witness segment, B2) | 992.0 | +0.02 / +0.03 / +0.02 | -0.01 / -0.01 / -0.01 | -0.13 / -0.34 / -0.34 | -0.49 / -0.70 / -0.69 | +0.02 / +0.02 / +0.02 | 599 | +0.5 | 16.7 |
| tube, tau 0 | 06 | hold 10 plain (control: all-zones hold clock, as before B2) | 992.0 | +0.05 / +0.06 / +0.05 | +0.03 / +0.03 / +0.03 | -0.08 / -0.28 / -0.28 | -0.44 / -0.64 / -0.63 | +0.02 / +0.02 / +0.02 | 720 | +0.9 | 16.7 |
| tube, tau 0 | 04 | hold 0 | 1062.8 | -0.01 / -0.00 / -0.01 | -0.05 / -0.05 / -0.05 | -0.16 / -0.32 / -0.32 | -0.45 / -0.61 / -0.61 | +0.03 / +0.02 / +0.02 | 0 | -0.9 | 15.8 |
| tube, tau 0 | 04 | hold 10 (witness segment, B2) | 1056.8 | +0.02 / +0.04 / +0.03 | -0.01 / -0.01 / -0.01 | -0.10 / -0.26 / -0.26 | -0.38 / -0.54 / -0.54 | +0.03 / +0.02 / +0.02 | 599 | +0.5 | 17.2 |
| tube, tau 0 | 04 | hold 10 plain (control: all-zones hold clock, as before B2) | 1056.8 | +0.08 / +0.09 / +0.08 | +0.05 / +0.05 / +0.05 | -0.05 / -0.20 / -0.20 | -0.33 / -0.48 / -0.48 | +0.03 / +0.03 / +0.02 | 761 | +0.8 | 17.2 |
| tube, tau 0 | 6 | hold 0 | 1222.2 | +0.10 / +0.11 / +0.10 | +0.05 / +0.06 / +0.06 | -0.09 / -0.25 / -0.25 | -0.38 / -0.55 / -0.55 | +0.16 / +0.12 / +0.12 | 0 | -0.8 | 14.5 |
| tube, tau 0 | 6 | hold 10 (witness segment, B2) | 1212.8 | +0.03 / +0.03 / +0.02 | -0.01 / -0.01 / -0.01 | -0.11 / -0.27 / -0.27 | -0.40 / -0.56 / -0.56 | +0.11 / +0.09 / +0.09 | 599 | +0.7 | 16.2 |
| tube, tau 0 | 6 | hold 10 plain (control: all-zones hold clock, as before B2) | 1212.8 | +0.19 / +0.20 / +0.19 | +0.16 / +0.15 / +0.16 | -0.02 / -0.18 / -0.18 | -0.31 / -0.47 / -0.47 | +0.12 / +0.09 / +0.09 | 823 | +0.9 | 16.2 |
| tube, tau 0 | 10 | hold 0 | 1285.0 | +0.09 / +0.10 / +0.08 | +0.04 / +0.04 / +0.04 | -0.13 / -0.36 / -0.36 | -0.54 / -0.76 / -0.76 | +0.14 / +0.10 / +0.10 | 0 | -0.8 | 13.4 |
| tube, tau 0 | 10 | hold 10 (witness segment, B2) | 1276.2 | +0.03 / +0.04 / +0.03 | -0.01 / -0.01 / -0.01 | -0.14 / -0.36 / -0.36 | -0.54 / -0.76 / -0.76 | +0.11 / +0.08 / +0.08 | 598 | +0.8 | 14.4 |
| tube, tau 0 | 10 | hold 10 plain (control: all-zones hold clock, as before B2) | 1276.2 | +0.25 / +0.26 / +0.25 | +0.21 / +0.21 / +0.21 | -0.03 / -0.25 / -0.24 | -0.43 / -0.64 / -0.64 | +0.10 / +0.07 / +0.08 | 838 | +0.8 | 14.4 |
| tube, tau 60 | 06 | hold 0 | 997.8 | -0.05 / -0.03 / -0.04 | -0.10 / -0.09 / -0.09 | -0.24 / -0.45 / -0.45 | -0.61 / -0.82 / -0.82 | +0.06 / +0.04 / +0.04 | 0 | -1.0 | 16.8 |
| tube, tau 60 | 06 | hold 10 (witness segment, B2) | 992.0 | +0.01 / +0.01 / +0.00 | -0.03 / -0.03 / -0.03 | -0.15 / -0.36 / -0.36 | -0.51 / -0.71 / -0.72 | +0.03 / +0.02 / +0.02 | 599 | +0.3 | 16.9 |
| tube, tau 60 | 06 | hold 10 plain (control: all-zones hold clock, as before B2) | 992.0 | +0.12 / +0.13 / +0.12 | +0.10 / +0.09 / +0.09 | +0.02 / -0.16 / -0.17 | -0.32 / -0.52 / -0.52 | +0.02 / +0.02 / +0.02 | 1021 | +0.9 | 16.9 |
| tube, tau 60 | 04 | hold 0 | 1062.8 | -0.03 / -0.02 / -0.02 | -0.06 / -0.06 / -0.06 | -0.17 / -0.34 / -0.34 | -0.46 / -0.62 / -0.62 | +0.03 / +0.02 / +0.02 | 0 | -1.2 | 16.3 |
| tube, tau 60 | 04 | hold 10 (witness segment, B2) | 1056.8 | +0.01 / +0.02 / +0.01 | -0.02 / -0.02 / -0.02 | -0.11 / -0.27 / -0.27 | -0.39 / -0.55 / -0.55 | +0.03 / +0.02 / +0.02 | 602 | +0.2 | 16.9 |
| tube, tau 60 | 04 | hold 10 plain (control: all-zones hold clock, as before B2) | 1056.8 | +0.16 / +0.17 / +0.16 | +0.13 / +0.13 / +0.12 | +0.02 / -0.13 / -0.13 | -0.26 / -0.41 / -0.41 | +0.02 / +0.02 / +0.02 | 1024 | +0.8 | 16.9 |
| tube, tau 60 | 6 | hold 0 | 1222.2 | +0.08 / +0.09 / +0.08 | +0.04 / +0.04 / +0.04 | -0.09 / -0.26 / -0.26 | -0.39 / -0.56 / -0.56 | +0.16 / +0.12 / +0.12 | 0 | -1.0 | 14.5 |
| tube, tau 60 | 6 | hold 10 (witness segment, B2) | 1212.8 | +0.01 / +0.01 / +0.00 | -0.02 / -0.02 / -0.02 | -0.12 / -0.28 / -0.28 | -0.41 / -0.57 / -0.57 | +0.11 / +0.09 / +0.09 | 599 | +0.4 | 15.9 |
| tube, tau 60 | 6 | hold 10 plain (control: all-zones hold clock, as before B2) | 1212.8 | +0.28 / +0.28 / +0.28 | +0.25 / +0.24 / +0.25 | +0.05 / -0.14 / -0.13 | -0.27 / -0.43 / -0.42 | +0.11 / +0.08 / +0.08 | 982 | +0.7 | 15.9 |
| tube, tau 60 | 10 | hold 0 | 1285.0 | +0.07 / +0.08 / +0.06 | +0.02 / +0.03 / +0.02 | -0.14 / -0.37 / -0.37 | -0.55 / -0.77 / -0.77 | +0.15 / +0.11 / +0.11 | 0 | -0.9 | 12.9 |
| tube, tau 60 | 10 | hold 10 (witness segment, B2) | 1276.2 | +0.01 / +0.00 / +0.00 | -0.01 / -0.02 / -0.02 | -0.15 / -0.37 / -0.37 | -0.55 / -0.77 / -0.77 | +0.11 / +0.08 / +0.09 | 598 | +0.4 | 14.6 |
| tube, tau 60 | 10 | hold 10 plain (control: all-zones hold clock, as before B2) | 1276.2 | +0.36 / +0.35 / +0.36 | +0.32 / +0.31 / +0.32 | +0.06 / -0.19 / -0.18 | -0.37 / -0.59 / -0.58 | +0.10 / +0.08 / +0.08 | 992 | +0.8 | 14.6 |
| tube, tau(T) | 06 | hold 0 | 997.8 | -0.05 / -0.03 / -0.04 | -0.10 / -0.09 / -0.09 | -0.24 / -0.45 / -0.45 | -0.61 / -0.82 / -0.82 | +0.05 / +0.03 / +0.03 | 0 | -1.0 | 16.7 |
| tube, tau(T) | 06 | hold 10 (witness segment, B2) | 992.0 | +0.01 / +0.02 / +0.01 | -0.03 / -0.03 / -0.03 | -0.15 / -0.36 / -0.35 | -0.51 / -0.71 / -0.71 | +0.03 / +0.02 / +0.02 | 603 | +0.4 | 16.6 |
| tube, tau(T) | 06 | hold 10 plain (control: all-zones hold clock, as before B2) | 992.0 | +0.11 / +0.12 / +0.11 | +0.09 / +0.09 / +0.08 | +0.01 / -0.18 / -0.18 | -0.34 / -0.53 / -0.53 | +0.02 / +0.02 / +0.02 | 985 | +1.0 | 16.6 |
| tube, tau(T) | 04 | hold 0 | 1062.8 | -0.03 / -0.01 / -0.02 | -0.06 / -0.06 / -0.06 | -0.17 / -0.34 / -0.33 | -0.46 / -0.62 / -0.62 | +0.03 / +0.02 / +0.02 | 0 | -1.1 | 16.4 |
| tube, tau(T) | 04 | hold 10 (witness segment, B2) | 1056.8 | +0.01 / +0.02 / +0.01 | -0.02 / -0.02 / -0.02 | -0.11 / -0.27 / -0.27 | -0.39 / -0.55 / -0.55 | +0.03 / +0.02 / +0.02 | 602 | +0.1 | 16.7 |
| tube, tau(T) | 04 | hold 10 plain (control: all-zones hold clock, as before B2) | 1056.8 | +0.16 / +0.17 / +0.16 | +0.13 / +0.13 / +0.13 | +0.02 / -0.13 / -0.13 | -0.26 / -0.41 / -0.41 | +0.02 / +0.02 / +0.02 | 1025 | +0.8 | 16.7 |
| tube, tau(T) | 6 | hold 0 | 1222.2 | +0.08 / +0.09 / +0.08 | +0.04 / +0.04 / +0.04 | -0.09 / -0.26 / -0.26 | -0.39 / -0.56 / -0.56 | +0.16 / +0.12 / +0.12 | 0 | -0.9 | 14.5 |
| tube, tau(T) | 6 | hold 10 (witness segment, B2) | 1212.8 | +0.01 / +0.01 / +0.00 | -0.02 / -0.02 / -0.02 | -0.12 / -0.28 / -0.28 | -0.41 / -0.57 / -0.57 | +0.12 / +0.09 / +0.09 | 599 | +0.4 | 15.9 |
| tube, tau(T) | 6 | hold 10 plain (control: all-zones hold clock, as before B2) | 1212.8 | +0.28 / +0.28 / +0.28 | +0.25 / +0.24 / +0.25 | +0.05 / -0.14 / -0.13 | -0.27 / -0.43 / -0.42 | +0.11 / +0.08 / +0.08 | 981 | +0.8 | 15.9 |
| tube, tau(T) | 10 | hold 0 | 1285.0 | +0.07 / +0.09 / +0.07 | +0.02 / +0.03 / +0.02 | -0.14 / -0.37 / -0.37 | -0.55 / -0.77 / -0.77 | +0.14 / +0.10 / +0.10 | 0 | -0.9 | 12.1 |
| tube, tau(T) | 10 | hold 10 (witness segment, B2) | 1276.2 | +0.02 / +0.02 / +0.01 | -0.01 / -0.02 / -0.01 | -0.15 / -0.37 / -0.36 | -0.55 / -0.77 / -0.76 | +0.12 / +0.09 / +0.09 | 608 | +0.2 | 14.7 |
| tube, tau(T) | 10 | hold 10 plain (control: all-zones hold clock, as before B2) | 1276.2 | +0.32 / +0.31 / +0.31 | +0.28 / +0.27 / +0.28 | +0.01 / -0.21 / -0.21 | -0.39 / -0.61 / -0.60 | +0.10 / +0.08 / +0.08 | 940 | +0.7 | 14.7 |
| fixed60 plant, tau 0 | 06 | hold 0 | 997.8 | -0.01 / -0.01 / -0.01 | -0.08 / -0.08 / -0.08 | -0.14 / -0.35 / -0.35 | -0.51 / -0.72 / -0.71 | +0.06 / +0.05 / +0.04 | 0 | -1.5 | 3.2 |
| fixed60 plant, tau 0 | 06 | hold 10 (witness segment, B2) | 992.0 | +0.02 / +0.02 / +0.02 | -0.02 / -0.02 / -0.03 | -0.08 / -0.28 / -0.28 | -0.44 / -0.64 / -0.64 | +0.03 / +0.03 / +0.03 | 599 | +0.0 | 3.4 |
| fixed60 plant, tau 0 | 06 | hold 10 plain (control: all-zones hold clock, as before B2) | 992.0 | +0.03 / +0.03 / +0.03 | +0.00 / +0.00 / -0.00 | -0.06 / -0.25 / -0.26 | -0.41 / -0.61 / -0.61 | +0.03 / +0.03 / +0.03 | 656 | +0.1 | 3.4 |
| fixed60 plant, tau 0 | 04 | hold 0 | 1062.8 | +0.01 / +0.00 / +0.00 | -0.05 / -0.05 / -0.05 | -0.09 / -0.26 / -0.26 | -0.38 / -0.54 / -0.54 | +0.06 / +0.04 / +0.04 | 0 | -1.2 | 3.1 |
| fixed60 plant, tau 0 | 04 | hold 10 (witness segment, B2) | 1056.8 | +0.03 / +0.02 / +0.02 | -0.02 / -0.02 / -0.02 | -0.06 / -0.22 / -0.22 | -0.34 / -0.49 / -0.49 | +0.05 / +0.04 / +0.04 | 599 | +0.1 | 3.1 |
| fixed60 plant, tau 0 | 04 | hold 10 plain (control: all-zones hold clock, as before B2) | 1056.8 | +0.04 / +0.04 / +0.04 | -0.00 / -0.00 / -0.00 | -0.05 / -0.20 / -0.20 | -0.33 / -0.48 / -0.48 | +0.05 / +0.04 / +0.04 | 647 | +0.3 | 3.1 |
| fixed60 plant, tau 0 | 6 | hold 0 | 1222.2 | +0.17 / +0.17 / +0.17 | +0.05 / +0.05 / +0.05 | -0.02 / -0.19 / -0.18 | -0.32 / -0.48 / -0.48 | +0.20 / +0.16 / +0.16 | 0 | -1.2 | 2.9 |
| fixed60 plant, tau 0 | 6 | hold 10 (witness segment, B2) | 1212.8 | +0.07 / +0.06 / +0.07 | -0.01 / -0.01 / -0.01 | -0.06 / -0.22 / -0.22 | -0.35 / -0.51 / -0.51 | +0.15 / +0.12 / +0.12 | 599 | +0.2 | 2.9 |
| fixed60 plant, tau 0 | 6 | hold 10 plain (control: all-zones hold clock, as before B2) | 1212.8 | +0.08 / +0.07 / +0.07 | -0.01 / -0.01 / -0.01 | -0.05 / -0.21 / -0.21 | -0.34 / -0.50 / -0.50 | +0.14 / +0.12 / +0.12 | 609 | +0.2 | 2.9 |
| fixed60 plant, tau 0 | 10 | hold 0 | 1285.0 | +0.18 / +0.17 / +0.18 | +0.03 / +0.03 / +0.03 | -0.04 / -0.27 / -0.27 | -0.45 / -0.68 / -0.68 | +0.19 / +0.15 / +0.15 | 0 | -0.9 | 2.6 |
| fixed60 plant, tau 0 | 10 | hold 10 (witness segment, B2) | 1276.2 | +0.09 / +0.08 / +0.08 | -0.01 / -0.02 / -0.01 | -0.08 / -0.30 / -0.29 | -0.48 / -0.69 / -0.69 | +0.15 / +0.12 / +0.12 | 598 | +0.2 | 2.8 |
| fixed60 plant, tau 0 | 10 | hold 10 plain (control: all-zones hold clock, as before B2) | 1276.2 | +0.10 / +0.09 / +0.09 | -0.01 / -0.01 / -0.01 | -0.07 / -0.29 / -0.29 | -0.47 / -0.69 / -0.69 | +0.14 / +0.12 / +0.12 | 605 | +0.2 | 2.8 |
| bare, tau 0 | 06 | hold 0 witness (1 s dwell) | 997.8 | -0.05 / -0.03 / -0.04 | -0.06 / -0.04 / -0.05 | -0.24 / -0.45 / -0.45 | -0.61 / -0.82 / -0.82 | +0.05 / +0.03 / +0.03 | 0 | -1.3 | 16.9 |
| bare, tau 0 | 04 | hold 0 witness (1 s dwell) | 1062.8 | -0.02 / -0.01 / -0.02 | -0.03 / -0.02 / -0.03 | -0.17 / -0.34 / -0.33 | -0.46 / -0.62 / -0.62 | +0.03 / +0.02 / +0.02 | 0 | -1.1 | 16.1 |
| bare, tau 0 | 6 | hold 0 witness (1 s dwell) | 1222.2 | +0.09 / +0.10 / +0.09 | +0.07 / +0.08 / +0.07 | -0.09 / -0.26 / -0.26 | -0.39 / -0.55 / -0.55 | +0.15 / +0.12 / +0.12 | 0 | -0.9 | 14.4 |
| bare, tau 0 | 10 | hold 0 witness (1 s dwell) | 1285.0 | +0.08 / +0.09 / +0.07 | +0.05 / +0.06 / +0.05 | -0.14 / -0.36 / -0.36 | -0.55 / -0.77 / -0.77 | +0.13 / +0.10 / +0.10 | 0 | -0.9 | 12.3 |
| tube, tau 0 | 06 | hold 0 witness (1 s dwell) | 997.8 | -0.03 / -0.01 / -0.02 | -0.08 / -0.07 / -0.07 | -0.22 / -0.43 / -0.43 | -0.59 / -0.80 / -0.80 | +0.05 / +0.03 / +0.04 | 0 | -0.6 | 16.9 |
| tube, tau 0 | 04 | hold 0 witness (1 s dwell) | 1062.8 | -0.01 / -0.00 / -0.01 | -0.05 / -0.05 / -0.05 | -0.16 / -0.32 / -0.32 | -0.45 / -0.61 / -0.61 | +0.03 / +0.02 / +0.02 | 0 | -0.9 | 15.8 |
| tube, tau 0 | 6 | hold 0 witness (1 s dwell) | 1222.2 | +0.10 / +0.11 / +0.10 | +0.05 / +0.06 / +0.06 | -0.09 / -0.25 / -0.25 | -0.38 / -0.55 / -0.55 | +0.16 / +0.12 / +0.12 | 0 | -0.8 | 14.5 |
| tube, tau 0 | 10 | hold 0 witness (1 s dwell) | 1285.0 | +0.09 / +0.10 / +0.08 | +0.04 / +0.05 / +0.04 | -0.13 / -0.36 / -0.36 | -0.54 / -0.76 / -0.76 | +0.14 / +0.10 / +0.11 | 0 | -0.8 | 13.4 |
| tube, tau 60 | 06 | hold 0 witness (1 s dwell) | 997.8 | -0.05 / -0.03 / -0.04 | -0.10 / -0.09 / -0.09 | -0.24 / -0.45 / -0.45 | -0.61 / -0.82 / -0.82 | +0.05 / +0.04 / +0.04 | 0 | -1.0 | 16.8 |
| tube, tau 60 | 04 | hold 0 witness (1 s dwell) | 1062.8 | -0.03 / -0.02 / -0.02 | -0.06 / -0.06 / -0.06 | -0.17 / -0.34 / -0.33 | -0.46 / -0.62 / -0.62 | +0.03 / +0.02 / +0.02 | 0 | -1.2 | 16.3 |
| tube, tau 60 | 6 | hold 0 witness (1 s dwell) | 1222.2 | +0.08 / +0.10 / +0.08 | +0.04 / +0.04 / +0.04 | -0.09 / -0.26 / -0.26 | -0.39 / -0.56 / -0.56 | +0.15 / +0.12 / +0.12 | 0 | -1.0 | 14.5 |
| tube, tau 60 | 10 | hold 0 witness (1 s dwell) | 1285.0 | +0.10 / +0.11 / +0.09 | +0.04 / +0.05 / +0.04 | -0.13 / -0.35 / -0.36 | -0.54 / -0.76 / -0.76 | +0.14 / +0.11 / +0.11 | 18 | -0.9 | 12.9 |
| tube, tau(T) | 06 | hold 0 witness (1 s dwell) | 997.8 | -0.05 / -0.03 / -0.04 | -0.10 / -0.09 / -0.09 | -0.24 / -0.45 / -0.45 | -0.61 / -0.82 / -0.82 | +0.05 / +0.03 / +0.03 | 0 | -1.0 | 16.7 |
| tube, tau(T) | 04 | hold 0 witness (1 s dwell) | 1062.8 | -0.03 / -0.01 / -0.02 | -0.06 / -0.06 / -0.06 | -0.17 / -0.34 / -0.33 | -0.46 / -0.62 / -0.62 | +0.03 / +0.02 / +0.02 | 0 | -1.1 | 16.4 |
| tube, tau(T) | 6 | hold 0 witness (1 s dwell) | 1222.2 | +0.08 / +0.09 / +0.08 | +0.04 / +0.04 / +0.04 | -0.09 / -0.26 / -0.26 | -0.39 / -0.56 / -0.55 | +0.15 / +0.12 / +0.12 | 0 | -0.9 | 14.5 |
| tube, tau(T) | 10 | hold 0 witness (1 s dwell) | 1285.0 | +0.08 / +0.09 / +0.07 | +0.02 / +0.03 / +0.02 | -0.14 / -0.36 / -0.37 | -0.55 / -0.77 / -0.77 | +0.14 / +0.10 / +0.10 | 0 | -0.9 | 12.1 |
| fixed60 plant, tau 0 | 06 | hold 0 witness (1 s dwell) | 997.8 | -0.01 / -0.01 / -0.01 | -0.08 / -0.08 / -0.08 | -0.14 / -0.35 / -0.35 | -0.50 / -0.71 / -0.71 | +0.06 / +0.05 / +0.04 | 0 | -1.5 | 3.2 |
| fixed60 plant, tau 0 | 04 | hold 0 witness (1 s dwell) | 1062.8 | +0.01 / +0.00 / +0.01 | -0.05 / -0.05 / -0.05 | -0.09 / -0.26 / -0.26 | -0.38 / -0.54 / -0.54 | +0.06 / +0.04 / +0.04 | 0 | -1.2 | 3.1 |
| fixed60 plant, tau 0 | 6 | hold 0 witness (1 s dwell) | 1222.2 | +0.17 / +0.17 / +0.17 | +0.05 / +0.05 / +0.05 | -0.02 / -0.19 / -0.18 | -0.32 / -0.48 / -0.48 | +0.19 / +0.16 / +0.16 | 0 | -1.2 | 2.9 |
| fixed60 plant, tau 0 | 10 | hold 0 witness (1 s dwell) | 1285.0 | +0.18 / +0.17 / +0.18 | +0.04 / +0.03 / +0.03 | -0.04 / -0.27 / -0.27 | -0.45 / -0.68 / -0.68 | +0.19 / +0.15 / +0.15 | 0 | -0.9 | 2.6 |

Worst over-fire / under-fire on S over all zones and cones:

| config | hold 0 arm | hold 10 arm (witness segment, B2) | hold 10 plain (control, all-zones clock) |
|---|---|---|---|
| bare, tau 0 | +0.10 / -0.05 | +0.04 / +0.01 | +0.31 / +0.09 |
| tube, tau 0 | +0.11 / -0.03 | +0.04 / +0.02 | +0.26 / +0.05 |
| tube, tau 60 (production cap) | +0.09 / -0.05 | +0.02 / +0.00 | +0.36 / +0.12 |
| tube, tau(T) (reading_hook wiring, uncapped) | +0.09 / -0.05 | +0.02 / +0.00 | +0.32 / +0.11 |
| fixed60 plant, tau 0 | +0.18 / -0.01 | +0.09 / +0.02 | +0.10 / +0.03 |

Reading it:
- **Hold 0 lands within the 0.35 target on S for every configuration and cone** (-0.05 to +0.11), but the plain hold-0 arm builds no dwell phase in the sim (no hold, the segment ends at the ramp), so it never exercised the arrival gate. The arm "hold 0 witness (1 s dwell)" gives the sim a 1 s dwell phase (`sfe_cfg_t.dwell1s_on`, what production enters for a 0-minute hold) and runs the hold clock: on the healthy owner presets it is identical to the plain arm (worst +0.09..+0.11 / -0.05..-0.03). The weak-zone rows below are where it matters. The measured reading is within 0.05 cone of S; tau 60 reads about 0.05 low.
- **Hold 10 as a witness segment (hold clock B2, 2026-12-20) lands within +0.04 / +0.00 cone on S** on the owner preset (bare, tube tau 0, tube tau 60, tau(T)), all
  cones. The hold wall time is 598-603 s (the programmed 600 s; the hold-wall check is 590..660 s, see the note after this list). **The hold 10 plain rows are the control**: a
  segment that is not the witness peak segment keeps the all-zones hold clock, so the arrival gate stretches the real hold to 720-1025 s on the tubed configurations
  (605-656 s on the fixed60 plant, which has no arrival wait) and over-fires by +0.03 to +0.36 cone (cone 10 with tau 60 is +0.36 / +0.35 / +0.36), growing with the cone and
  with the actual hold. The design assumes exactly 600 s, and the cone solver designs the peak for it, which is why only the witness segment is freed. The extra time is the arrival
  gate, not the tube lag in the plant. The 0.35 landing check now applies to hold 0 and to the witness hold 10 for every cone (the earlier 0.40 limit for cone 10 / tau 60 is gone).
- The hold-wall check (`hold (s)` within 590..660 s on the owner preset, witness arm) measures 598-599 s on the cone 06/04/6/10 bare rows and 598-599 s on tau 60 (602 s cone 04): the
  hold-wall number counts from the first tick the setpoint is within 0.01 C of the peak to the tick the schedule ends, a 1-2 s convention offset on the 600 s programmed hold, which is why the lower bound is 590, not 600.
- Hold clock rule (`hold_clock_wait_tick`): on the witness segment the hold TIMER starts when the median driving zone is within the arrival band (2 of 3, the first of 2, the only
  zone of 1) and is latched for the dwell; the gate, the stretch budget, the guard deferral and the finish-short latch still wait for every zone. The late zone therefore gets less
  than the programmed hold. Weak zone (`KILN_TUBE_PART=weak`: size_3h_3z preset, bottom element at 0.80 power, bootstrap gains, S offsets bottom / middle / top): cone 10 plain
  +0.28 / +0.82 / +0.82 with a 1454 s hold, B2 -0.27 / +0.06 / +0.07 with 598 s; cone 04 plain -0.02 / +0.16 / +0.16 (641 s), B2 -0.03 / +0.15 / +0.14; cones 06 and 6 have identical S offsets in both arms
  (599 s both). Worst over / under over the four cones: B2 +0.15 / -0.27, plain +0.82 / -0.02. With a 0-minute dwell (1 s dwell phase, `KILN_TUBE_PART=weak`, S bottom / middle / top):
  cone 10 plain +0.55 / +1.42 / +1.44 (1321 s), witness -0.39 / +0.05 / +0.06; cone 04 -0.12 / +0.08 / +0.07 both; cone 6 +0.01 / +0.19 / +0.19 both; cone 06 +0.02 both; worst over / under
  witness +0.19 / -0.39, plain +1.44 / -0.12. The default run includes a reduced part (cone 10 only, about 3 s) with checks: witness arms worst over <= +0.35 and worst under >= -0.45
  (a kiln with one element at 80 % power lands the weak zone 0.27-0.39 cone low and the others on target; the limit is not -0.35).
- Stalled-zone case, outside the hold clock package (`KILN_TUBE_WEAK_FRAC=0.70`, report only): with the bottom element at 0.70 power both clocks fail. Cone 6 hold 10: witness -0.50 / +0.66 / +0.67 (901 s) against
  plain +0.67 / +1.82 / +1.81 (3691 s); cone 10 hold 10 witness -0.03 / +2.23 / +2.24, hold 0 witness +0.93 / +3.25 / +3.25 with G1 heating failed x5; the zone stalls below the band and the schedule keeps waiting for it.
- @C and @L read colder than S by construction (they lag the element/load): @C -0.09 to -0.45, @L -0.3 to -0.8 cone at hold 0. This is the observer-node offset
  `sim_witness` already tracks; it is not a firing error of S.
- The cooling tail adds +0.02 to +0.16 cone on S in the 60 min after the end (more at the hotter cones).
- The old schedule (`KILN_TUBE_SCHED_LEGACY=1`, labelled "legacy (over-fires by construction)", programmed 500 C/h cool) is still reachable: end of hold S +0.28 / +0.29 / +0.28 at bare cone 06 and about +0.35 to +0.38 at cone 04, with its tail
  +0.02 to +0.03 on top; the +1 cone of the first version was the whole-run integral.
- The firmware heat-work estimator on the controller reading (node 4 in the code, not printed) was not re-compared here.

tau(T) rows with the engine fed the raw reading (`KILN_TUBE_AT_RAW=1 KILN_TUBE_PART=at,cones KILN_TUBE_CFG=1,2,3`; capped additionally `KILN_TUBE_SCHED_CAP=60 KILN_TUBE_CFG=1,3`), S at the end of the hold:

| config | 06 hold 0 / hold 10 | 04 | 6 | 10 |
|---|---|---|---|---|
| tube, tau(T) uncapped, engine on raw | -0.05 / +0.10 | -0.03 / +0.16 | +0.08 / +0.28 | +0.07 / +0.37 |
| tube, tau(T) capped 60, engine on raw | -0.05 / +0.11 | -0.03 / +0.16 | +0.08 / +0.28 | +0.07 / +0.31 |

(middle zone; the three zones are within 0.02 of each other.)

### 1.6 Low-temperature holds with the T_test gains (Part 3c; 60 s means, so the SSR-window ripple is not counted)

| config | 120 C: reading / TRUE overshoot, p2p (C) | 200 C | 300 C | 600 C | false trips in this run |
|---|---|---|---|---|---|
| bare (tube gains) | 5.2 / 5.2, 7.3 | 6.0 / 6.0, 7.8 | 4.7 / 4.7, 6.3 | 3.1 / 3.1, 3.3 | 0 |
| tube, tau 0 | 2.7 / **8.3**, 5.6 | 3.0 / 7.8, 5.6 | 2.9 / 6.0, 3.8 | 1.8 / 2.0, 1.9 | G3 x4 |
| tube, tau 60 | 2.0 / 7.3, 3.1 | 2.3 / 6.3, 2.7 | 3.2 / 5.3, 2.9 | 1.7 / 1.6, 1.6 | G3 x2 |
| tube, tau(T) uncapped | 8.1 / 7.9, 3.2 | 9.1 / 8.7, 4.0 | **12.0 / 10.4**, 5.3 | 2.6 / 2.4, 1.8 | G3 x14 |
| tube, tau(T) capped 60 | 2.0 / 7.2, 2.7 | 2.5 / 6.3, 2.9 | 3.2 / 5.4, 2.9 | 1.9 / 1.9, 1.7 | G3 x4 |

With the tube the true overshoot is 6-8 C at 120-300 C while the reading shows under 3 C (bare plant, same gains: 5-6 C, all
visible). tau 60 (or the capped schedule) halves the
oscillation (p2p 5.6 to about 3 C). The uncapped physical schedule makes the low holds worse.

### 1.7 Lead error: true field minus reading, middle zone, 60 s means (Part 3d)

| rate | T (C) | tau 0 (raw) | tau 60 | tau(T) uncapped | tau(T) capped 60 |
|---|---|---|---|---|---|
| 60 C/h | 100 | +9.3 | +7.7 | +12.0 | +9.4 |
| 60 C/h | 600 | +0.9 | +0.4 | +0.2 | +0.4 |
| 60 C/h | 1250 | +0.6 | -0.5 | +0.3 | +0.3 |
| 150 C/h | 100 | +16.8 | +13.6 | -5.2 | +13.6 |
| 150 C/h | 300 | +7.5 | +5.9 | -0.2 | +5.2 |
| 150 C/h | 900 | +2.0 | -1.2 | +0.7 | +0.7 |
| 150 C/h | 1250 | +1.5 | **-3.7** | +0.9 | +0.8 |
| 300 C/h | 100 | +57.4 | +40.2 | -3.1 | +40.1 |
| 300 C/h | 300 | +16.8 | +11.8 | -0.7 | +11.8 |
| 300 C/h | 900 | +4.0 | -2.5 | +1.8 | +1.4 |

A negative value means the controller reads hotter than the field (over-lead). tau 60 over-leads above 900 C. The uncapped
schedule removes the low-T ramp error, but its holds are worse (1.6) and it trips G3 3x as often.

### 1.8 Real faults (Part 2b; cone 10 schedule, 1 h peak hold, then the programmed 500 C/h cool of the first version, kept explicitly for these rows; the first trip opens K4)

Delay is from injection to the first trip. "true" is the field at the trip.

| fault | bare | tube tau 0 | tube tau 60 | tube tau(T) capped | fixed60 plant | CT evidence (prototype, 20 s) |
|---|---|---|---|---|---|---|
| welded SSR, bot, at 13 C | G3 155 s / 66 C | G3 **467 s / 115 C** | G3 383 s / 102 C | G3 380 s / 101 C | G3 305 s / 81 C | **36 s** |
| welded SSR at 600 C | G3 230 s / 640 C | G3 257 s / 643 C | G3 206 s / 637 C | G3 205 s / 637 C | G3 413 s / 661 C | **20-21 s** |
| welded SSR at 1250 C | G3 482 s / 1281 C | G3 473 s / 1281 C | G3 546 s / 1285 C | G3 591 s / 1288 C | G3 761 s / 1298 C | 122-259 s (relay mostly on) |
| all SSRs stuck on at the 1285 C peak | G5 130 s / 1301 C | G5 140 s / 1302 C | G5 78 s / 1296 C | G5 125 s / 1301 C | G5 281 s / 1307 C | 71-72 s (tau 60: none before its 78 s G5) |
| dead element (bot) at 600 C | G1 940 s / 555 C | G1 989 s | G1 977 s | G1 978 s | G1 1070 s | **47-53 s** |
| K4 open at 600 C | G4 829 s | G4 896 s | G1 902 s | G1 903 s | G4 985 s | **47-53 s** |
| TC pulled out at 600 C (bot) | G4 620 s / 681 C | G4 639 s / 680 C | G4 637 s / 683 C | G4 637 s / 681 C | G4 720 s / 683 C | none (current normal) |
| TC pulled out at 1000 C (mid = J7) | G4 620 s / 1056 C | G4 625 s / 1052 C | G4 625 s | G4 625 s | G4 720 s | none |
| TC shorted at the head, 600 C | G4 600 s / 678 C | G4 600 s / 678 C | same | same | same | none |

After the cut the true field rose at most 1 C above its value at the trip: K4 open stops the rise at once in this plant.

### 1.9 S1 / guard 5 overshoot from the tube alone (Part 2c; all zones welded from a 1250 C hold, only S1/G5 armed)

| config | reading rate at the trip (C/min) | true field at the trip (C) | delay after true 1300 C (s) |
|---|---|---|---|
| bare | 3.0 | 1301.0 | 20 |
| tube, tau 0 | 3.0 | 1301.7 | 33 |
| tube, tau 60 (capped lead, lead 0.8 C at the trip) | 3.1 | 1300.9 | 18 |
| tube, tau 60, old fixed lead (reference) | 3.1 | 1298.6 | trips before true 1300 |
| tube, tau(T) | 3.0 | 1301.0 | 19 |
| fixed60 plant | 3.0 | 1306.0 | 120 |

At the peak the tube is fast (15 s) and the kiln slow (3 C/min at full power), so the true overshoot of S1/G5 is under 2 C.

### 1.10 Prototype: guard 3 settle window = max(120 s, k x measured first response) (Part 4a)

k is applied per zone as soon as its first response is measured. "w600" is the weld at 600 C: delay / true at the trip.

| config | k | settle used bot / mid / top (s) | bring-up false trips | low-T schedule false trips | weld 13 C | w600 | weld 1250 C |
|---|---|---|---|---|---|---|---|
| tube, tau 0 | 0 (stock 120) | 120 | G3 x1 | G3 x4 | 467 s / 115 C | 257 s / 643 C | 473 s / 1281 C |
| tube, tau 0 | 1.0 | 152 / 140 / 146 | G3 x1 | G3 x3 | 467 / 115 | 262 / 644 | 491 / 1282 |
| tube, tau 0 | **1.5** | 228 / 210 / 219 | **0** | **0** | 470 / 115 | 329 / 652 | 580 / 1287 |
| tube, tau 0 | 2.0 | 304 / 280 / 292 | 0 | 0 | 519 / 122 | 395 / 660 | 668 / 1291 |
| tube, tau 0 | 3.0 | 456 / 420 / 438 | 0 | 0 | 618 / 137 | 528 / 676 | 712 / 1293 |
| tube, tau 60 | 1.5 | 177 / 153 / 176 | G1 x2 (not G3) | G3 x1 | 383 / 102 | 245 / 642 | 598 / 1288 |
| tube, tau 60 | 2.0 | 236 / 204 / 234 | G1 x2 | 0 | 393 / 103 | 298 / 648 | 669 / 1291 |
| tube, tau(T) capped 60 | 2.0 | 236 / 204 / 234 | 0 | 0 | 388 / 102 | 297 / 648 | 714 / 1294 |

## 2. Findings

1. **Hypothesis confirmed.** The tube lag goes from 437 s at 50 C to 20 s at T_test (1105 C) and 15 s at 1250 C. The fixed
   60 s is wrong at both ends.
2. **The guard 3 false trip is the tube's cold lag plus SSR hold-off.** The sim reproduces it at 27 min (real 25 min): heat held
   off 160 s, +4.0 C at 1.1 C/min (real +4.2 C, 1.41 C/min). With the tube, every candle and bring-up shows G3 x1-4. Bare: 0.
3. **tau 60 makes the owner's all-zones autotune fail in two ways.**
   - (a) G1 trips on the top zone in the climb to T_test (9.4 h): "rose -13 C in 5 min". Guards 1/2 take the smaller of the
     raw and the compensated rise, and the compensated reading swings with the SSR ripple (inferred mechanism, not traced
     tick by tick).
   - (b) The relay phase stops: "relay cycling but only 22 C swing (need >= 40 C), element may be dead". The engine measures its
     hysteresis h on the executor's compensated `actual_c` (`profile_executor_autotune.c:179` feeds `az_ws_feed`). It then runs
     the relay and its stall guard on raw readings (`az_rl_read`). The compensation triples h: 20 C against 6.4 C on raw.
   - Even a correct tube tau (the uncapped schedule, 20 s at T_test) doubles h and fails. Feeding the engine the raw reading
     fixes (b) for every configuration; it does not fix (a).
4. **tau 60 false-trips S1 (Pico) and G5 at cone 10.** At the end of the 1285 C hold, raw + max(0, lead) reached 1308 C while the
   true field peaked at 1291 C: G5 x32-44, S1 x8-10, against abs_max 1300 (fixed-tau lead, old schedule with a 600 s hold at the chart temperature; with the production cap of section 7 and the corrected
   schedules the max raw+lead is 1291 / 1285 C). A real kiln would end the firing on the Pico S1 latch. The "+0.2-0.3 cone over-fire at cones 6/10" of the first version was the schedule artifact of 1.5; the corrected
   tables show tau 60 within +0.09 / -0.05 cone at hold 0.
5. **The tube costs weld detection mostly when cold.**
   - Welded SSR at 13 C: G3 at 467 s, with the field at 115 C (bare: 155 s, 66 C).
   - At 600 C and 1250 C the tube adds little (257 s against 230 s; 473 s against 482 s).
   - S1/G5 overshoot at the peak is under 2 C for every tube configuration (the fixed60 preset overstates it: 6 C, 120 s).
6. **Per-zone CT evidence is 5-20x faster than any thermal guard and is blind to the tube** (a ratio against the chosen 20 s `CT_PROTO_S` window, a parameter).
   - Weld: 20-36 s when the relay is commanded off.
   - Dead element / K4 open: 47-53 s, against 830-1070 s for G1/G4.
   - The Pico S3 cannot see a single welded zone while other zones are commanded: it is kiln-wide.
7. **The physical tau(T) schedule (uncapped) is harmful at low temperature.** A 300-600 s lead amplifies noise. The result is G3
   x14 per candle and 8-12 C reading overshoot at the 120-300 C holds, and ±30 % point errors do not change the picture. **Capped
   at 60 s**, it combines the good parts:
   - tau-60-like low holds;
   - no S1/G5 false trip (max raw+lead 1293 C);
   - cone change within +0.05;
   - zero bring-up trips;
   - weld detection equal to tau 60.
8. **Low-temperature control.** With the T_test gains the tube hides the overshoot at 120-200 C (8.3 C true against 2.7 C
   read; bare 5.2 C). Oscillation p2p is 5.6 C. This does not justify a gain schedule: all values are under 10 C and come from a candle
   hold.
9. **Side finding, not tube-related.** A pulled-out or head-shorted TC is caught only by G4 drift at 600-720 s (the 600 s drift period plus the band exit; tested only during ramps and only as a full pull-out reading ambient), with the field
   +50-80 C over the injection point (all configurations). G2 did not trip while ramping.

## 3. Recommendations (ranked by safety value, then accuracy)

| # | recommendation | numbers | risk | size |
|---|---|---|---|---|
| 1 | **CT-first evidence per zone.** Weld = current while the zone's own relay is commanded off for 20 s. Dead element / K4 = no current while commanded on for 20 s. Make G3 and G1 consult it when the CTs are commissioned, and keep the thermal paths as a slow fallback. | Weld 20-36 s against 155-761 s; dead / K4 47-53 s against 830-1070 s. Tube-independent, so no thermal false trips from the tube. | CT calibration and presence (a summed-CT kiln cannot attribute per zone, so keep the thermal fallback there). The window has to cover the SSR window edge (min on 10 s). | M: ESP guard inputs need the per-zone amps from the link. Pico unchanged. |
| 2 | **Guard 3 settle window from the measured response:** `off_settle_s = max(120, 1.5 x l_meas)` per zone, once l_meas exists. | Tube tau 0: bring-up G3 1 to 0, low-T 4 to 0. Weld delay +3 s at 13 C, +72 s / +9 C at 600 C, +107 s / +6 C at 1250 C. k = 2 is the margin choice (+138 s / +17 C at 600 C). | Slower thermal weld catch where there is no CT (bounded by the numbers). | S: a per-zone cfg value the executor already has the input for. |
| 3 | **Set the owner kiln's tc_sheath_tau_s to 0 now** (until 4 lands). | Removes the cone-10 S1/G5 false trips (1308 to 1290), the climb G1 trip and the relay failure. Costs: low-T holds p2p 3 to 5.6 C, cone change -0.06 to -0.08 (inside ±0.35). | Low: the tube-tau-0 configuration is the only one that completed the autotune unmodified. | config only (owner decision) |
| 4 | **Engine snapshot on the uncompensated reading** (`actual_cal_c`, raw + offset, the same signal `az_rl_read` uses) for the dwell / fit / relay h. | tau 60: h 20.0 to 6.4 C, relay completes. Identification unchanged (K within 0.2 %, same Kp / Ti). | Low. It is a mismatch between two phases of the same engine (h measured on one signal, swing judged on another). | S |
| 5 | **Lag compensation as a capped schedule, not a fixed tau:** tau(T) = min(60 s, two-point radiative fit), with no reset on tau change (tc_lag_comp.c resets on any change today). The cold point comes from the bring-up first response; the hot point defaults to 20 s for a tube. | Against tau 60: no S1/G5 false trips (max 1293 C), cone change +0.04/+0.05 instead of +0.26, bring-up trips 0. Against tau 0: low-T p2p 5.6 to 2.7 C. | Medium: needs 4 (any lead breaks the relay h) and a lead estimator that tolerates a moving tau. | M |
| 6 | **Wizard: ask "tubed yes/no" only.** Tubed means a capped schedule plus the guard 3 window from l_meas. Do not ask for a number: the owner's 60 is wrong by 7x cold and 3x hot, and the firmware measures the cold response anyway. | as 2 and 5 | Low | S (UI + defaults) |
| 7 | **What the firmware should self-measure:** l_meas per zone (it already does: 140-150 s tubed against 23 s bare; it tells tubed from bare with no question); the raw dwell noise at T_test for h; not the hot tube tau. | The relay's L at T_test is 15-19 s against a true 34 s (tube 20 s plus transport 25 s), too coarse to separate the tube. | - | S |
| 8 | Low-T gain or dead-time schedule: **not recommended** on these numbers. | True overshoot under 10 C at 120-300 C (8.3 C max); tau 60 or the capped schedule reduces p2p by half. | - | - |
| 9 | Side finding: reading-collapse plausibility (reading falling faster than the kiln can cool while the duty is high). | TC pulled / shorted caught at 600-720 s (G4) with +50-80 C true overshoot. | Low | S (not tube-related; separate item) |

## 4. The tau(T) schedule used

1/tau = a + b T_K³ through two points. The "truth" points of the owner preset are 50 C to 437 s and 1105 C to 20 s.

The compensation is the production algorithm (two cascaded derivative low-passes, tf = clamp(tau/4, 5, 60), lead clamp ±60 C)
re-evaluated every tick, without the reset on tau change.

Sensitivity (`KILN_TUBE_SCHED_ERR`; error rows ran with the engine fed raw, `KILN_TUBE_AT_RAW=1`; cone change against bare
bot / mid / top):

| cold / hot point error | low-T false trips | 300 C hold reading overshoot | cone 10 change | relay (engine on raw) |
|---|---|---|---|---|
| 1.0 / 1.0 | G3 x14 | 12.0 C | +0.07 / +0.07 / +0.08 | pass (fails with the stock engine) |
| 0.7 / 0.7 | G3 x13 | 6.8 C | +0.06 / +0.07 / +0.07 | pass |
| 0.5 / 1.0 | G3 x10 | 7.1 C | +0.06 / +0.06 / +0.06 | pass |
| 1.3 / 1.3 | G3 x20 | 15.9 C (600 C hold: 15.9 C) | +0.23 / +0.11 / +0.24 | pass |
| 1.0 / 2.0 | G3 x19 | 17.8 C (600 C hold: 32.0 C) | +0.12 / +0.02 / +0.13 | pass |
| capped at 60 s | G3 x4 | 3.2 C | +0.04 / +0.04 / +0.05 | pass |

The cap is what makes it work. The error of the cold point hardly matters once capped.

## 5. What could not be measured, and caveats

- **Hot tube time constants are model-only.** The tube is calibrated against the cold first response alone:
  - assumed 13 mm OD / 2 mm wall mullite-like tube, eps 0.7, 2.0 mm wires;
  - the 600-1250 C values (66 to 15 s) come from the radiation model;
  - the real tube geometry and material are unknown.
- **The bottom zone's 227 s first response is not reproduced** (sim 152 s). A slower bottom (bias 0.25) gave 203 s but made the
  relay phase fail even on the bare plant, so it was not used.
- **SSR-window ripple at the TC is unverified.** Two results depend on its amplitude, which the sim may overstate (raw relay h
  6.3 C at 1105 C through the tube):
  - the tau 60 S1/G5 false trips at cone 10 and the climb G1 trip;
  - the relay h numbers (bare 13 C; the bare relay fails on it).
  The direction of the tau 60 effect (lead amplifies the ripple) does not depend on the amplitude.
- **Pico.** J7 is modelled as the middle zone's raw reading plus the same lead as the ESP's zone (the Pico runs its own estimator
  on J7). S12 (cold junction) is not tube-related and was not exercised. TC-range and L-5 heat evidence enter only through S2, and
  S2 never tripped. CT amps are 14 A on / 0 A off with no noise.
- **Witness learner (3d) not run:** the harness has no witness sets. Only the firmware heat-work offset on the controller reading
  was compared with the true offset (within 0.07 cone).
- **The programmed 500 C/h cool** (first version of the cone schedules) produces G4 drift trips in every configuration (bare too): the kiln cannot cool that fast. It is
  no longer in the cone schedules (section 8); a later firmware package that needs the trips sets `KILN_TUBE_COOL_C_PER_H`.
- **Gains.** Configurations whose autotune failed borrow the tube-tau-0 gains for the firing parts. Configurations whose autotune
  completed get the same gains as tube tau 0.
- **The guard mirror** follows E3Q:
  - relay_held_off = duty under 10 s of a 60 s window;
  - sanity rate and drift band are mirrored;
  - guard 8 is on at 150 C / 1800 s.
- **Noise.** TC noise is 0.3 C; the relay h results are the same at 0.1 C and 0 C.

## 6. Reproduce

Build with `powershell -ExecutionPolicy Bypass -File firmware\KilnFW\App\test\build_host_tests.ps1 -Only '^sim_tube_study'`. The
default run (Part 1 only) takes about 0.05 s (unchanged). From `firmware/KilnFW/App/test/build`:

```
KILN_TUBE_PART=all ./kilnctl_host_tests_sim_tube_study.exe                                   # 1.1-1.10 (about 25 s)
KILN_TUBE_AT_RAW=1 KILN_TUBE_PART=at,cones,low KILN_TUBE_CFG=1,2,3 ./kilnctl_host_tests_sim_tube_study.exe   # engine fed raw
KILN_TUBE_AT_RAW=1 KILN_TUBE_SCHED_CAP=60 KILN_TUBE_CFG=1,3 KILN_TUBE_PART=at,cones,low,lead,faults,s1,g3 ./kilnctl_host_tests_sim_tube_study.exe
KILN_TUBE_AT_RAW=1 KILN_TUBE_SCHED_ERR=1.3,1.3 KILN_TUBE_CFG=1,3 KILN_TUBE_PART=at,cones,low ./kilnctl_host_tests_sim_tube_study.exe
KILN_TUBE_VERBOSE=1 ... (every trip with the engine phase; with a programmed cool, the guard 4 detail)
KILN_TUBE_COOL_C_PER_H=500 KILN_TUBE_PART=cones KILN_TUBE_CFG=0,1,2 ...   # programmed cool appended to the cone schedules (run cut 60 min after the hold)
KILN_TUBE_SCHED_LEGACY=1 KILN_TUBE_PART=cones KILN_TUBE_CFG=0,1,2 ...      # adds the legacy arm (over-fires by construction)
```

Sim additions:
- `sim_plant.c/.h`: `SIM_TUBE_TWO_STAGE`, `sim_tube_tau_wall_s`, `sim_tube_tau_wire_s`.
- `sim_kiln_presets.c/.h`: `sim_kiln_preset_owner`, `SIM_OWNER_TC_BARE/TUBE/FIXED`.
- `sim_firing_eval.c/.h`: the `reading_hook` and plant accessors.
- `sim_autotune_fake_exec.c/.h`: `g_fx_snap_reading_hook`.

Every addition defaults to off, so existing harnesses are unchanged.

## 7. Result: the capped lead (tclagsched-A, 2026-12-19)

Change: `tc_lag_comp_step` no longer uses the configured `tc_sheath_tau_s` as the lead time constant everywhere. The lead and the
derivative filter use `tc_lag_comp_effective_tau_s(configured, measured)` = min(configured, cap(measured temperature)). The cap is
60 s up to 600 C, 31 s at 900 C, 20 s at 1100 C and 15 s from 1250 C, straight lines in between. It only ever lowers the configured
value; 0 stays 0 (off). The filter state is kept when the effective tau moves along the temperature, so there is no reset and no
sensor-outage flag; only a change of the CONFIGURED tau resets, as before. A zone set to 15 s or less, or run at 600 C or less
with 60 s or less, behaves bit for bit as before (pinned in `test_tc_lag_comp.c`).

Harness change: the "tube, tau 60" configuration now runs the production path (`sfe_cfg_t::tc_cfg_tau_s`: `tc_lag_comp_step` on the
controller's reading, identification on the measured reading, the lead handed to the guards from the tick info), and its guard 4
copy adds the lead to the band (capped 30 C) as `profile_executor_guard_drift_band_c` does. "tube, tau(T)" (CMP_SCHED) is kept as a
comparison: it still compensates through `reading_hook` (the old wiring, identification fed the compensated reading) with the full
physical schedule, which section 2 found harmful; the production cap does not replace that experiment, so it stays.

Before = commit 89c1a014c, after = the cap, same harness settings (`KILN_TUBE_PART=all KILN_TUBE_CFG=1,2`, owner preset, configured tau 60). Before
used the old fixed-tau wiring in the harness and in production; the "before" autotune therefore ran on the pre-change production lead.

| item | before (fixed 60 s) | after (capped) |
|---|---|---|
| all-zones autotune | FAILED (state 6: zone 1 relay guard, 22 C swing in 15 min) | completes (state 5, "relay measured: four settled cycles"), 12.5 h |
| bring-up guard trips (ESP / Pico) | 2 / 0 (G1 heating failed z2, twice, at 9.4 h and 9.7 h) | 0 / 0 |
| relay h on the controller reading at the dwell end | 20.0 C | 12.4 C (raw 6.3 C both) |
| firings, false trips while heating, cone 06 / 04 / 6 / 10 | G3 x2 / 0 / 0 / G3 x2 | G3 x2 / 0 / 0 / G3 x2 (same: these are the guard 3 settle trips of section 2) |
| cone 10 trips while cooling (old programmed 500 C/h cool, whole cool counted) | G4 x8, G5 max temp x44, Pico S1 abs max x10 | G4 x9, G5 0, Pico S1 0 |
| cone 10 max reading / max raw + lead | 1307 / 1307 C | 1293 / 1293 C |

Cone offset per zone: the first version's table ("before" +0.31 ... +1.38 cone, "after" about +1) scored the whole run including the cool against the chart temperature plus a 600 s hold,
and its "+1 cone comes from the plant" reading was wrong. The cause is the schedule and the scoring (1.5): with the fixed schedules the capped lead (tube tau 60 in the table of 1.5) is within +0.09 / -0.05 cone at
hold 0 (cones 06 / 04 / 6 / 10: -0.03 / -0.02 / +0.09 / +0.08 on the middle zone) and +0.12 to +0.36 at hold 10, the same as bare (+0.09 to +0.31) and tube tau 0 (+0.05 to +0.26): the cap neither causes nor
removes an over-fire. Max true field above the programmed peak (60 s mean): at most +1.5 C (bare cone 06 hold 10) and below the peak at hold 0. The cone 10 "trips while cooling" row above and its G4 drift x9 refer to the old programmed cool.

Cost of the shorter lead: guard 5 and S1 see less lead near the ceiling. Stuck-on from a cone 10 firing: guard 5 trips at 124 s instead of 78 s, true field 1301 C
instead of 1296 C. All SSRs stuck on from a 1250 C hold (Part 2c): first S1/G5 trip at a true 1300.9 C with the capped lead at setting 60 (18 s after true 1300 C; before the cap 1298.6 C; with no lead 1301.7 C, 33 s after). The earlier
figure of 1301.7 C was the uncompensated result. A setting above 60 s strengthens the hot lead (effective tau = min(60, setting, cap x clamp(setting / 60, 1, 1.5)); 90 s and above act as 90 s). Real faults (Part 2b) are detected as before within +-60 s: weld 380 / 206 / 591 s (13 / 600 / 1250 C) against
383 / 206 / 546 s, K4 open 840 s against 902 s, TC pulled out and shorted unchanged.

Lead error (Part 3d, 60 s mean, true field minus controller reading, middle zone) at 60 C/h: +0.3 C at 900, 1100 and 1250 C (before -0.2, -0.3, -0.5); at 300 C/h: +1.5 / +3.6 / +1.3 C
(before -2.5 / -0.1 / +7.6). The cap under-leads a fast ramp slightly; the fixed 60 s over-led it.

The Pico (SaftyFW) compiles the same `tc_lag_comp.c`; its host tests (`test_thermo_task_faults.c`) pin the cap and run the stuck-on rows with fixed-lag plants.

Cone 10 "G4 drift x9" (cooling column), checked with `KILN_TUBE_VERBOSE=1`: they fall INSIDE the schedule's controlled-cool segment (it began at 53697 s; the setpoint is still
falling from 1285 toward 600 C at 500 C/h, so the executor is running and guard 4 would be too), not after the schedule ended. All three zones, three trips each: zones 0 / 1 / 2 at
55117 / 55191 / 55198 s ("after settling": reading +56 to +58 C above the setpoint, 1420 s into the cool), then again at 56316-56397 s (+130 C) and 57515-57596 s (+215 to +218 C). Band 25.0 C
(the lead is negative while cooling, so the offset adds nothing). The kiln cools freely, far slower than the 500 C/h setpoint, so it drifts ever further above it; in count mode the harness
clears the trip and the same drift trips again every 1200 s. In production the first trip would end the cool request. The same trips exist at tube tau 0 and before the cap (x9 / x8): the cap does not cause them.

## 8. Model and design choices behind the numbers

Read the numbers above with these in mind (the first four are what a reviewer found worth stating on 2026-12-20):

- **The hot tube time constant is model-only.** 15-20 s at 1100-1250 C comes from the radiation model of an assumed tube (section 5), not a measurement. The
  conclusion "a fixed 60 s lead over-corrects 2-4x" at the peak scales with it: if the real hot tube is slower, the over-correction is smaller.
- **The tube model has no static offset by construction** (no steady-state reading error between the tip node and the TC bead); every offset in the tables is a lag or a
  ripple effect, never a calibration offset.
- **The 13-16 C SSR-window ripple on S comes from the element bias and capacity choice** of the owner preset (the element swings against a small tip node over the 60 s window).
  It is why the tables use 60 s means, and the relay h and the tau 60 S1/G5 results depend on its amplitude (section 5).
- **Detection times of the current sensor are the chosen 20 s window** (`CT_PROTO_S`): "5-20x faster than the thermal guards" is a ratio against that parameter.
- **The pulled-out thermocouple "600-720 s"** is the 600 s guard 4 drift period plus the band exit, tested only during ramps and only as a full pull-out that reads ambient
  (a partial pull-out or a hold would differ).
- **Guard 4 in a programmed cool faster than the kiln cools: closed (g4cool, 2026-12-20).** An above-band zone whose commanded duty was zero for a whole drift window and whose raw reading fell by at least 0.25 x the modelled natural cooling over the window (floor 0.5 C; 0.5 C per window with no model) is cooling slower than programmed, not drifting: guard 4 does not trip and the window restarts (SAFETY_CASE.md, guard 4). Measured with `KILN_TUBE_COOL_C_PER_H` = 500, 300 and 150 on cones 06, 04, 6 and 10, both arms, bare, tube tau 0 and tube tau 60: guard 4 trips 0 in every run (before: x6 per run at 500 and 300, first at +56, +130, +215 C above the setpoint; none at 150); the only cool trip left is a guard 2 at 150 C/h on cone 10, tube tau 60, hold 0, identical before and after. A weld at the start of a programmed 500 C/h cool is still caught by guard 3 at the same delay and temperature as before the change (bare: 225 s / 1272 C from 1250 C, 108 s / 634 C from 600 C; tube tau 60: 240 s / 1273 C and 130 s / 637 C; the new Part 2b2 table, which also has half-power and w 0.2 welds with and without the CT path; `KILN_TUBE_WELD_EXT=1` adds the w 0.2 and CT rows to the default w 1.0 / 0.5 ones), and partial welds are bounded by Pico S3, the CT path and guard 8 (SAFETY_CASE.md, guard 4; Part 2b3 has the guard 4 time to trip per weld fraction). A 500 C/h cool from cone 10 down to 800 C followed by a 30 min hold: guard 4 trips 0 (bare and tube tau 60); the sim's fake executor has no CL-03 wait, so there the hold started when the setpoint reached 800 C and ran its full 1800 s while the zones were still above the band. The default run checks one case (cone 06, 500 C/h, bare and tube tau 60: zero guard 4 trips). The schedule itself is unchanged: the setpoint keeps falling as programmed, and a following hold waits for the zones to come down (CL-03 `dwell_too_hot` holds the dwell timer while a zone is above the band, when the dwell began above it).
- **Scoring choices:** the end of the hold is the end of the schedule (hold 0) or the start of the programmed cool; the cone node @C is the study's own 120 s lag of the mean of element and load (no plant change);
  the measured reading is the TC reading after the plant's quantiser and noise, without the lead.

## 9. Slow first response in ordinary profile runs (firstresp phase 1b, 2026-12-20)

Question: does guard 3 false-trip in ordinary (non-autotune) profile runs below 600 C when the cold first response is as slow as the real kiln's bottom zone (227 s) or slower, and would a stored first response (ROADMAP row "Store the measured first response in the zones config", schema v30) help? Phase 1 consumer survey: no consumer shows a gain from the stored value in sim (guard 3 already gets a 300 s floor; the relay start prediction uses the hot dead time; feasibility ignores dead time). Phase 1b result: the 20 C margin path false-trips, and a stored first response cannot help it (the margin path ignores the response time by design).

Harness (all default off): `KILN_TUBE_ZOD` / `KILN_TUBE_ZWIRE` per-zone tube OD and wire diameter (`sim_kiln_owner_params_t::tube_od_mm_z/tube_wire_d_mm_z`); `sim_firing_eval` `start_c` (warm start, `sim_kiln_set_uniform`) and `pause_t0_s/pause_t1_s` (every relay off in a window); `KILN_TUBE_PART=frcal` (direct cold first-response probe), `=fr` (the rows below; never in "all"), `KILN_TUBE_G3COLD=<s>` (prototype: the guard 3 margin settle for a tube zone raised to this cold value, faded 600 to 900 C, latched at heat-off; harness-side via `off_settle_s`), `KILN_TUBE_FRWELD=1` (weld rows 13/300/600 C with and without CT).
Calibration (bring-up first response own relay-on to +1 C, raw, bot/mid/top): default 152/140/146; row A `KILN_TUBE_ZOD=14.4,13,13 KILN_TUBE_ZWIRE=5,2,2` gives 221/140/146 (bottom tube only; wire diameter alone saturates near 205 and is non-monotonic); row B `KILN_TUBE_ZOD=40,40,40 KILN_TUBE_ZWIRE=5,5,5` gives 301/274/291. Run: `KILN_TUBE_AT_RAW=1 KILN_TUBE_SCHED_CAP=60 KILN_TUBE_PART=fr KILN_TUBE_CFG=1,3` (cfg 1 tube tau 0, cfg 3 tube tau(T) capped 60), gains from the same sim's accepted bring-up (stored hot dead time, nothing else).

Trips per run (cold settle used 300 s in every row; bot zone's maximum rise after a heat-off in C):

| run | default 152 s (tau0 / tau(T)) | A 221/140/146 (tau0 / tau(T)) | A bot max rise C | B ~290 s (tau0 / tau(T)) |
|---|---|---|---|---|
| hold 90 C 2 h, full rate | 0 / G3 x1 | G3 x2 / G3 x2 | 43 | G3 x6 / G3 x6 + G4 |
| hold 90 C 2 h, 60 C/h | 0 / 0 | G3 x1 / 0 | 18 / 15 | G3 x6 / G3 x5 |
| hold 120 C 2 h, full rate | 0 / 0 | G3 + G4 / G3 x2 | 40 | G3 x5 / G3 x6 + G4 |
| ramp 150 C/h to 600 C | 0 / 0 | G3 x1 / G3 x1 | 26 / 22 | G3 x7 / G3 x6 |
| hold 250 C 1 h after full-rate ramp | 0 / 0 | 0 / 0 | 8.5 / 5.3 | G3 x2 + G4 / G3 x2 |
| pause 15 min at 200 C, resume | 0 / 0 | G3 x1 / G3 x1 | 26 / 22 | G3 x7 + G4 / G3 x6 |
| start at 80 C (residual heat) to 250 C | 0 / 0 | 0 / 0 | 13 / 10 | G3 x3 / G3 x1 |

Every trip is the 20 C absolute margin path ("heat commanded off 130 to 435 s but temperature rose 20.0 C"), a few the rate path; none is made by a response time (the margin is judged from the configured 120 s). The bottom reading keeps rising for 600 to 1250 s after a heat-off (time of the maximum rise: A 634 to 1245 s, B 900 to 1620 s), which is 2 to 4 times the 300 s settle. Mid and top zones in A rise 0.0 to 11 C for 36 to 315 s and do not trip.

Fix evaluated (tau(T) config, row A, `KILN_TUBE_G3COLD`): a cold margin settle of 450 or 600 s removes none of the full-rate trips (the rise is still above 20 C at 600 s: 40 C); 900 s removes the 150 C/h ramp and the pause trips but leaves both full-rate holds (rise 41 to 43 C at 900 s). Cost in welded-relay detection (delay s / true C at the trip, no CT): weld at 13 C 585 s / 132 C (production) against 866 / 174 (450), 1016 / 195 (600), 1195 / 221 (900, then only S2); weld at 300 C 230 s / 639 C against 591 / 397, 741 / 417, 938 / 721 (900, then only G4 drift); at 600 C 230 s production, 558 / 678 and 707 / 695 at 450 and 600. With CT the current path catches the weld at 505 s (13 C), 230 s (300 C) and 199 s (600 C) in every setting. A cold-settle rise is therefore not a sound fix without CT.

Caveats: the bottom zone of the sim (bias 0.6, slab stand-in) shows a field about twice its reading at cold full power, so its post-heat-off rise is larger than anything measured on the real kiln (real first false trip: +4.2 C in 160 s); the default 152 s sim already sits at 19.9 C against the 20 C margin on the bottom zone in the full-rate holds. The sim has no pause in the executor (relays forced off for 900 s, PID keeps running). Run on 2026-12-20, no device contact.

## 10. Guard 3 margin: current sensors and two margin candidates (firstresp phase 1c, 2026-12-20)

Current sensors. `thermal_guard.c` rate path only: `rate_blocked = in->ct_evidence && in->ct_veto` (line 721). The 20 C margin check (`off_window_elapsed_s >= off_settle_s && delta > runaway_margin_cfg`, line 699) has no CT condition. The executor sets `ct_veto = ok && g3_on_a[zi] >= thr_a` (`profile_executor.c` 497-499, latch of the highest on-current seen with the relay on this run, expiry after 30 s of on-time below the threshold). Proven zero current therefore never vetoes the margin. Harness (the real `thermal_guard_tick`, `KILN_TUBE_CT=1`, `KILN_TUBE_CTDECAY=10|20`): tau(T) config trips are unchanged by the CT at both decays: default 152 s 1 of 8 runs (hold 90 C full rate), row A (221 s) 4 of 8 (hold 90 and 120 full rate x2 each, ramp 150 C/h x1, pause x1), row B (about 290 s) 8 of 8; only the rate-path trips disappear (row B 60 C/h hold G3 x5 to x3). The CT does catch a weld (current path: 505 s / 120 C at 13 C, 230 s / 348 C at 300 C, 199 s / 635 C at 600 C on row A).

Margin candidates (tube zones only, cold only, faded to today's margin 600 to 900 C, no new stored field, no stored model = today's margin; harness `KILN_TUBE_MARGIN=1|2`, `KILN_TUBE_MLOOK`, `KILN_TUBE_MCAP`). Both also make the rate path wait for the extended margin (without that, rate-path trips of 1.1 to 3.6 C/min at 420 s remain).
1. Delivered heat: margin = 20 + max(0, model full-power rate x on-seconds in the look-back - rise the reading already showed), cap. Runs with a trip, default / A / B: L 300 s 1 / 4 / 8, L 600 s 0 / 3 / 6 (cap 40 or 80 changes nothing: the model rate is a hot fit and underestimates the cold heating rate, so the extra is small). Weld detection is unchanged from production. Not sound.
2. Lag lead: margin = 20 + min(cap, tau(T) uncapped x model full-power rate x mean duty over the look-back), L 300 s, cap 40 C: runs with a trip 0 / 0 / 4 of 8 (row B trips are guard 4 drift, a real over-shoot above the band, not guard 3). Weld, no CT, delay s / true C (production -> candidate): row D (152 s) 13 C 398/104 -> 545/126, 300 C 231/349 -> 280/356, 600 C 205/637 -> 216/638; row A (221 s) 13 C 585/132 -> 745/156, 300 C 273/354 -> 325/361, 600 C 230/639 -> 245/641; 50 % weld at 300 C 572/337 -> 693/344 (A); a 20 % partial weld is not detected by production or by the candidate (max reading 552 C). With CT identical to production. No model: identical to production (G3K=0 rows). It needs the cold end of the tau(T) schedule (437 s at 50 C in the sim, from the true tube); without a stored first response or a measured cold lag the uncapped cold tau is not known on the real kiln, so candidate 2 is sound only if that comes from the tube setting.

## 11. G3MARGIN: the CT veto on guard 3's margin path (2026-12-20)

Production change (`thermal_guard.c`, one condition and `THERMAL_GUARD_MARGIN_CT_EXTRA_C` = 40 C, additive, review 2026-12-20 replaced the first 3x multiple): when `ct_evidence && ct_veto` and `ct_current_a < ct_weld_threshold_a`, the 20 C absolute margin is the configured margin plus 40 C (60 C at the default). The widened margin survives a stale CT of up to 10 s and current at or above the threshold until it has been sustained 10 s (one new state bool). Everything else (the current path, no CT, CT lost or stale, a CT not yet seen live, guards 1/2/4/5/7/8, the Pico) is as before. Harness: the real `thermal_guard_tick` with `KILN_TUBE_CT=1`, `KILN_TUBE_CTDECAY=10|20` (the CT keeps reading on-current this long after the relay opens), tau(T) config, same schedules as section 9. Rows: D = default 152 s; A = 221/140/146 s; B = about 290 s; C = the real kiln's cold full-power rate (see below).

Row C. The owner's kiln climbed 1.6 to 1.8 C/min at mean duties 0.14 to 0.32 from 19 C, about 6 to 7 C/min at full power cold, against about 20 C/min in the sim preset. Scaled: the firing's installed power x 0.33 (`KILN_TUBE_FIREPWR=0.33`, firing only). The autotune at 0.33 power does not complete (it stops "too slow for the 16 h limit"), so the gains and model come from the full-power bring-up, a deviation. Tube parameters are the preset's (first response 158/138/127 s on the compensated reading, 203/183/195 raw at 0.33 power in the bring-up).

Runs with a G3 trip out of 8 (first column = no CT or CT, before the change, identical; then CT after the change at decay 10 and 20):

| row | before (G3 trips per run) | after, CT 10 s | after, CT 20 s |
|---|---|---|---|
| D 152 s | 1 run (90 C full rate) | 0 | 0 |
| A 221 s | 4 runs (90 and 120 full rate x2, ramp 150 C/h x1, pause x1) | 0 | 0 |
| B ~290 s | 8 runs (x1 to x6) | 0 G3, guard 4 drift x3 / 0 / x3 / 0 / x1 / 0 / x1 / 0 | same |
| C real rate | 0 | 0 | 0 |

Largest legitimate rise after a heat-off, bottom / mid / top, in the realistic runs (60 C/h candling holds, 150 C/h ramp, pause and resume, residual-heat start): D 6.6 / 5.2 / 3.9 C; A 22.1 / 4.8 / 4.6 C; B 48.9 / 40.2 / 38.1 C; C 2.0 / 0.8 / 1.3 C. Full-rate holds: A 43 C, B 55 C. All under the 60 C backstop; B's 55 C is 92 % of it. Row C suggests the owner's kiln has margin, from a firing at 0.33 power with the gains of a full-power autotune and a heating rate extrapolated from the first 25 minutes of a lag-dominated cold climb (the autotune itself does not finish at 0.33 power); the false trips of sections 9 and 10 need a heating rate about 3 times that one. The harness CT input is idealised (veto true from t = 0, a fixed 3 A threshold, no latch expiry), so the CT-stuck rows below are the worst case.

Weld detection with the CT, delay s / true C at the trip (decay 10): D 321/92, 200/345, 174/633 at 13 / 300 / 600 C; A 505/120, 230/348, 199/635, identical to before (current path). A 50 % weld at 300 C: 334/324 (D), 369/324 (A); a 20 % weld is not detected before or after (max reading 552 C).
CT stuck at zero after it was seen live (`KILN_TUBE_CTSTUCK=1`; the backstop is the only temperature verdict left): D 657/143, 470/382, 503/673; A 846/171, 516/387, 528/674 (13 / 300 / 600 C), against, with the 20 C margin and no CT, D 398/104, 231/349, 205/637 and A 585/132, 273/354, 230/639; 50 % weld at 300 C 1170/375 (D), 1192/374 (A). No CT: unchanged (the same numbers as section 10 "production").

Host tests (`test_thermal_guard.c`, "G3MARGIN"): CT live at 0 A trips at 60 C (tick 242), not 20 C; CT lost mid-window trips at 20 C (tick 81); current at or above the threshold keeps 20 C (a 30 s settle trips at tick 6, before the current path); CT never seen live keeps 20 C; no CT keeps 20 C (tick 13); a frozen reading trips guard 7 at the same tick with and without the veto (guard 7 runs only with duty > 0, so the test freezes the reading with heat off, then turns heat on). Review additions (M1, L3): CT stale for 2 s at a 31 C rise does not trip; stale longer than 10 s trips on the configured margin; one above-threshold sample does not trip; 10 s of sustained current drops the margin back; sustained current trips through the current path at the same tick with and without the veto; a 50 C margin widens to 90 C and a 7 C margin to 47 C.

Rerun after the review change (additive +40 C, widened margin kept through a stale CT of up to 10 s): the trips table (CT decay 10 and 20 s, rows D, A, B) and the weld rows (with CT, and with the CT stuck at zero) are identical to the numbers above; the sim harness CT input never goes stale. Row C with the CT stuck at zero: weld at 13 / 300 / 600 C is caught by the margin at 3060 / 4843 / 6823 s and 170 / 457 / 699 C (the 20 C of the real-rate kiln heat very slowly), the 20 % and 50 % rows are caught by guard 1 (heating failed) first.

## 12. Guard 3 margin without per-zone current sensors (g3noct phase 1, 2026-12-20, measure only)

Harness only (`sim_tube_study.c`, `KILN_TUBE_PART=fr KILN_TUBE_CFG=1,2 KILN_TUBE_AT_RAW=1 KILN_TUBE_SCHED_CAP=60 KILN_TUBE_FRWELD=1`, rows D/A/B/C of section 9/11, `KILN_TUBE_CTOT=66000` for the calibrated owner rows). New prototype modes `KILN_TUBE_MARGIN=3|5|6|7` and `KILN_TUBE_TAUMUL`; all act only when a tube is declared (config "tube, tau 60"), cap 40 C, faded to today's margin from 600 to 900 C, rate path waits for the extended margin; "tube, tau 0" is bit-identical to production in every row (checked). 3 = margin + min(40, rate over the 120 s before heat-off x declared tau); 5 = while the 90 s-window rise is slowing, margin + 40 held 60 s; 6 = ROADMAP candidate (run's own raw first response x model full-power rate x mean duty over 300 s); 7 = 6 with the rate measured over the 120 s before heat-off.

Envelope (bottom zone, tau 60 config, max reading rise after heat-off, C; first response 152 / 221 / 301 s for D / A / B): hold 90 C full rate 20 / 43 / 55; hold 120 C full rate 17 / 41 / 54; hold 90 C at 60 C/h 7 / 16 / 29; 150 C/h ramp 1.5 / 23 / 49 (pause and resume at 200 C the same); hold 250 C after a full-rate ramp 2 / 5 / 31; start at 80 C 3 / 11 / 26. Row C (real cold rate): at most 1.8 C. CTOT 66000 rows: at most 1.9 C, no G3 trip. Bring-up autotune: only row B trips (1 G3 at 2546 s, rise 23-24 C against 20). Tube setting 0 with a physical tube trips the same (A 6 of 8 runs, B 8 of 8): a candidate cannot help it without a declared tube.

Candidate table (tau 60 declared; tubed runs with a trip out of 8; weld delay s / true C, no CT; weld at 13 C, 300 C, 600 C, then 50 % weld at 300 C):

| mode | D | A | B | C | weld D | weld A | weld B |
|---|---|---|---|---|---|---|---|
| base | 1 | 4 | 8 | 0 | 398/104, 231/349, 206/637, 532/336 | 585/132, 273/354, 231/641, 567/337 | 830/170, 324/360, 236/640, 687/343 |
| M3 | 0 | 2 | 7 | 0 | 429/109, 255/353, 239/641, 599/340 | 624/138, 302/358, 266/645, 629/341 | 872/176, 362/365, 274/645, 747/347 |
| M5 | 1 | 2 | 7 | 0 | 398/104, 231/349, 206/637, 895/358 | unchanged | 830/170, 324/360, 236/640, 784/349 |
| M6 | 0 | 2 | 4 | 0 | 430/109, 262/354, 242/642, 617/341 | 635/140, 324/361, 292/648, 684/344 | 904/181, 402/370, 323/651, 848/353 |
| M7 | 0 | 1 | 4 | 0 | 450/112, 292/358, 306/649, 680/345 | 666/144, 366/367, 373/658, 766/349 | 944/187, 479/381, 432/664, 943/359 |

CTOT 66000 (real heating rate): no guard 3 false trip with or without a candidate; weld D 13 / 300 / 600 C base 2324/163, 4174/498, 1745/673 (M3 1802/675, M7 1859/677 at 600 C; the others equal); A base 2851/190, 3679/476, 1789/674 (M3 1842, M7 1903 at 600 C); the 50 % weld is not detected in any. Wrong by 2x (row A, tau 60): M3 at 0.5x 4 of 8 (no help), at 2x 2 of 8; M7 at 0.5x 2 of 8, at 2x 0 of 8 with welds later (13 C 743/156, 600 C 524/676); M6 reads no tube value. tau 0: bit-identical in every mode.

Ruling (coordinator, 2026-12-20): no production change. At the real heating rate there are no false trips and the rise is under 2 C; the candidates cure only part of the fast tubed rows and each delays welded-relay detection on kilns with no current sensor to back it up. Reopen only on a real false trip (M6 with the measured pre-off rate, cap 40 C).

Base of these measurements: commit 857054e3c (before the guard 1/2 duty-rail gate, G12-01). The table has not been re-measured on a later base; the harness knobs it names are unchanged.
