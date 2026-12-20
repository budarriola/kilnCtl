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

Schedules:
- 06 and 10: candle at 80 C/h to 120 C, hold 1 h. 04 and 6: no candle.
- Then the fast rate (06 150, 04 300, 6 150, 10 100 C/h) to peak - 100 C, 60 C/h to the peak, hold 10 min.
- Then a controlled cool at 500 C/h to 600 C.

| config | 06 | 04 | 6 | 10 | peak: max raw+lead (C), cone 10 |
|---|---|---|---|---|---|
| bare, tau 0 | 0 | 0 | 0 | 0 | 1292 |
| tube, tau 0 | G3 x4 | 0 | G3 x1 | G3 x4 | 1290 |
| tube, tau 60 | G3 x2 | 0 | 0 | G3 x2, **G5 x32-44 + Pico S1 x8-10** (at the end of the peak hold) | **1307-1308** (true max 1291) |
| tube, tau(T) uncapped | G3 x14 | G4 x3 | G3 x1 | G3 x14 | 1293 |
| tube, tau(T) capped 60 (engine on raw) | G3 x4 | 0 | 0 | G3 x4 | 1293 |
| fixed60 plant, tau 0 | G3 x16 | 0 | 0 | G3 x16 | 1287 |

Notes:
- Every G3 trip is in the first 0.1-0.4 h: the bring-up or the candle, heat held off 160 s, +3.7 to +8.4 C.
- The controlled 500 C/h cool adds 6-11 G4 drift trips in every configuration, bare included. The schedule cools faster than the
  kiln can, so these are not counted above (see 5).
- No trips from S2, S8 (33.3 C/min), S3, G2, G7 frozen or G8 cross-zone (150 C / 1800 s) in any run.

### 1.5 Cone result per zone (Part 3b; equivalent-cone offset on the witness heat-work scale, change against bare)

The absolute offsets include the 10 min hold (bare: cone 6 +1.00, cone 10 +1.11). Compare the changes.

| config | 06 bot / mid / top | 04 | 6 | 10 |
|---|---|---|---|---|
| tube, tau 0 | -0.05 / -0.05 / -0.05 | -0.05 / -0.05 / -0.03 | -0.08 / -0.08 / -0.08 | -0.06 / -0.06 / -0.06 |
| tube, tau 60 | +0.01 / 0.00 / +0.01 | +0.01 / +0.01 / +0.03 | **+0.20 / +0.19 / +0.04** | **+0.26 / +0.18 / -0.06** |
| tube, tau(T) uncapped | +0.02 / +0.01 / +0.01 | 0.00 / 0.00 / +0.02 | -0.02 / -0.01 / -0.01 | +0.07 / +0.07 / +0.08 |
| tube, tau(T) capped 60 | +0.01 / 0.00 / 0.00 | 0.00 / 0.00 / +0.02 | -0.02 / -0.01 / -0.01 | +0.04 / +0.04 / +0.05 |
| fixed60 plant | -0.05 / -0.07 / -0.06 | -0.05 / -0.08 / -0.04 | -0.17 / -0.19 / -0.18 | -0.14 / -0.16 / -0.15 |

Everything is inside ±0.35 cone. tau 60 is the only real shift: +0.2-0.3 cone on bot/mid at cones 6/10. The firmware's own
heat-work offset (on the controller reading) tracks the true mid-zone offset within 0.07 cone, except tau 60 at cone 10
(+1.41 against +1.29, 0.12).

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

### 1.8 Real faults (Part 2b; cone 10 schedule, 1 h peak hold; the first trip opens K4)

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
| tube, tau 60 | 3.1 | 1298.6 | trips before true 1300 |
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
   true field peaked at 1291 C: G5 x32-44, S1 x8-10, against abs_max 1300. A real kiln would end the firing on the Pico S1 latch.
   tau 60 also over-fires bot/mid by +0.2-0.3 cone at cones 6/10.
5. **The tube costs weld detection mostly when cold.**
   - Welded SSR at 13 C: G3 at 467 s, with the field at 115 C (bare: 155 s, 66 C).
   - At 600 C and 1250 C the tube adds little (257 s against 230 s; 473 s against 482 s).
   - S1/G5 overshoot at the peak is under 2 C for every tube configuration (the fixed60 preset overstates it: 6 C, 120 s).
6. **Per-zone CT evidence is 5-20x faster than any thermal guard and is blind to the tube.**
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
9. **Side finding, not tube-related.** A pulled-out or head-shorted TC is caught only by G4 drift at 600-720 s, with the field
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
- **The controlled 500 C/h cool in the cone schedules** produces G4 drift trips in every configuration (bare too). The cool is
  faster than the kiln can, so it is a harness schedule artifact; it was not checked against the production cooling behaviour.
- **Gains.** Configurations whose autotune failed borrow the tube-tau-0 gains for the firing parts. Configurations whose autotune
  completed get the same gains as tube tau 0.
- **The guard mirror** follows E3Q:
  - relay_held_off = duty under 10 s of a 60 s window;
  - sanity rate and drift band are mirrored;
  - guard 8 is on at 150 C / 1800 s.
- **Noise.** TC noise is 0.3 C; the relay h results are the same at 0.1 C and 0 C.

## 6. Reproduce

Build with `powershell -ExecutionPolicy Bypass -File firmware\KilnFW\App\test\build_host_tests.ps1 -Only '^sim_tube_study'`. The
default run (Part 1 only) takes about 0.1 s. From `firmware/KilnFW/App/test/build`:

```
KILN_TUBE_PART=all ./kilnctl_host_tests_sim_tube_study.exe                                   # 1.1-1.10 (about 20 s)
KILN_TUBE_AT_RAW=1 KILN_TUBE_PART=at,cones,low KILN_TUBE_CFG=1,2,3 ./kilnctl_host_tests_sim_tube_study.exe   # engine fed raw
KILN_TUBE_AT_RAW=1 KILN_TUBE_SCHED_CAP=60 KILN_TUBE_CFG=1,3 KILN_TUBE_PART=at,cones,low,lead,faults,s1,g3 ./kilnctl_host_tests_sim_tube_study.exe
KILN_TUBE_AT_RAW=1 KILN_TUBE_SCHED_ERR=1.3,1.3 KILN_TUBE_CFG=1,3 KILN_TUBE_PART=at,cones,low ./kilnctl_host_tests_sim_tube_study.exe
KILN_TUBE_VERBOSE=1 ... (every trip with the engine phase)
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
| cone 10 trips while cooling | G4 x8, G5 max temp x44, Pico S1 abs max x10 | G4 x9, G5 0, Pico S1 0 |
| cone 10 max reading / max raw + lead | 1307 / 1307 C | 1293 / 1293 C |

Cone offset per zone, bottom / middle / top (in cones, true field; bare tube: +0.25 / +0.35 / +0.90 / +1.04 at cones 06 / 04 / 6 / 10 on the middle zone). Target
within 0.35 cone. Over-fire is positive; there is no under-fire in any row.

| cone (peak C) | before | after | max true field above peak (after, C) |
|---|---|---|---|
| 06 (998) | +0.31 / +0.31 / +0.31 | +0.28 / +0.29 / +0.28 | 8 |
| 04 (1063) | +0.41 / +0.42 / +0.41 | +0.40 / +0.41 / +0.40 | 8 |
| 6 (1222) | +1.20 / +1.18 / +1.02 | +0.98 / +0.98 / +0.97 | 8 |
| 10 (1285) | +1.38 / +1.29 / +1.04 | +1.14 / +1.12 / +1.12 | 8 |

The cone 6 and 10 over-fire of about +1 cone is the same as with no compensation at all (tube tau 0: +0.92, +1.06): it comes from the plant, not
from the lead, and is not changed by the cap beyond -0.2 cone and the per-zone spread closing. Cone 04 is +0.40 (tube tau 0: +0.35), 0.05 over the 0.35 target and equal
to the uncompensated run.

Cost of the shorter lead: guard 5 and S1 see less lead near the ceiling. Stuck-on from a cone 10 firing: guard 5 trips at 124 s instead of 78 s, true field 1301 C
instead of 1296 C. All SSRs stuck on from a 1250 C hold (Part 2c): first S1/G5 trip at a true 1301.7 C (before 1298.6 C), the same as the uncompensated tube. The trip is
33 s after the true field passes 1300 C; before, it came before that. Real faults (Part 2b) are detected as before within +-60 s: weld 380 / 206 / 591 s (13 / 600 / 1250 C) against
383 / 206 / 546 s, K4 open 840 s against 902 s, TC pulled out and shorted unchanged.

Lead error (Part 3d, 60 s mean, true field minus controller reading, middle zone) at 60 C/h: +0.3 C at 900, 1100 and 1250 C (before -0.2, -0.3, -0.5); at 300 C/h: +1.5 / +3.6 / +1.3 C
(before -2.5 / -0.1 / +7.6). The cap under-leads a fast ramp slightly; the fixed 60 s over-led it.

Open: the Pico (SaftyFW) compiles the same `tc_lag_comp.c`, so its J7 lead is capped the same way when it is next built; its host tests (`test_thermo_task_faults.c`,
taus 180 and 300) were not run or changed in this package.

Cone 10 "G4 drift x9" (cooling column), checked with `KILN_TUBE_VERBOSE=1`: they fall INSIDE the schedule's controlled-cool segment (it began at 53697 s; the setpoint is still
falling from 1285 toward 600 C at 500 C/h, so the executor is running and guard 4 would be too), not after the schedule ended. All three zones, three trips each: zones 0 / 1 / 2 at
55117 / 55191 / 55198 s ("after settling": reading +56 to +58 C above the setpoint, 1420 s into the cool), then again at 56316-56397 s (+130 C) and 57515-57596 s (+215 to +218 C). Band 25.0 C
(the lead is negative while cooling, so the offset adds nothing). The kiln cools freely, far slower than the 500 C/h setpoint, so it drifts ever further above it; in count mode the harness
clears the trip and the same drift trips again every 1200 s. In production the first trip would end the cool request. The same trips exist at tube tau 0 and before the cap (x9 / x8): the cap does not cause them.
