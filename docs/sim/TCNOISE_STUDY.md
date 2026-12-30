# TCNOISE: the top thermocouple that follows its own heater

Study of 2026-12-26, prototype only. Shipped firmware behaviour is unchanged by what this commit contains (the only code changes are default-off switches of the host sims, `data/tcnoise/prototype_hooks.patch`). No kiln was contacted: `logs/kiln_runs/autotune_2026-12-25/readings.csv` was only read (copy of the columns used: `data/tcnoise/readings_cols.csv`, no address or credentials). The real run was still in its hold at 956 C when this was written (last row 07:23:24Z); the autotune had NOT reached its relay test, so nothing about the relay test is measured on the real kiln.

**Built 2026-12-26 (parts (a) and (c); (b) NOT built), rebuilt the same day on the RAW signal (section 7).** `firmware/KilnFW/App/drivers/control/tc_noise_detect.h` (pure, header-only, `tcn_t` per zone in the PSRAM executor state `zone_runtime_t::tcn`), called once per executor tick (1 s) by `tcnoise_tick_all` (`profile_executor_ridethru.c`, after the relays are applied; raw reading, relay command) and by the all-zones autotune's relay phase (`az_rl_tcnoise`, which also tells the executor through `profile_executor_tcnoise_mark` so the run card and the LCD show it live), advice only. The rule: around each own relay edge, the mean of the raw reading in the 6 s before it (not earlier than 6 s after the edge before it) against the mean from 6 to 14 s after it, minus the trend before it; a step of at least the zone's limit (3 C, four times the zone's healthy rise per 10 s, and three times 10 s of the slope just before that edge) with the edge's sign (or consistently the opposite) is an event, three in 30 minutes latch; flat sides, a stray-jump dominance rule and a neighbour veto keep it from false alarms; limit 3 C at least and four times the zone's own healthy rise per 10 s (configured max ramp or measured, rises only). Real raw log: the top zone latches in the times of the final rule in the later sections (these first numbers are from the 2 s version; the final latch times are in section 7 and the margin tables); the middle and bottom zones never. Every one of 60 phases latches at duties 0.05 to 0.95 (windows 60 and 120 s, minimum on or off time 2 and 10 s) within 5 minutes; isolated 8 C spikes (4 and 15 an hour) latch 0 of 120 runs each. sim_at_e3q: all 26 presets 0 flagged runs, largest step / limit 0.45. Shown on the dashboard run card (`tc_noise`, public), as one line on the LCD home strip in turns with the progress block, and as the autotune result flag `tc_disturbed` on every result path (part (c), flag only). No history event (no existing code fits). `docs/WEB_STATUS_KEYS.md`, `docs/AUTOTUNE_ALL_ZONES.md`.**

**Correction 2026-12-26 (section 7): the amplitudes and the decay in sections 1 to 4 were measured on the LAG-COMPENSATED reading (`actual_c`), which amplifies fast steps about 2.5 times and gives them a decay. The RAW reading, the one the controller and the detector get, is a TWO-LEVEL OFFSET (a step within one sample, then flat) of a median 2 to 7 C, shrinking over about 2 h. The simulation claims of section 3 are re-run on that model in section 7.6; read section 7 first.**

## Summary

- **[WITHDRAWN 2026-12-26, measured on the lag-compensated reading; the raw steps are in section 7.1]** **What it is (measured).** From 06:29:33Z (947 C) the top zone's reading (log `z0`) moves with that zone's own heater. In the sample in which the heater opens it reads **10.7 C low on average** (sd 3.2, range 0 to 16.5; one 28 C), in the next samples after it closes it reads **+1.6, +1.9, +0.8, +0.3 C (medians; means +2.8, +2.8, +1.0, +0.2) above the trend**, sometimes +10 to +19 in the first one, and is back to the trend in 40 s. In this window (06:30Z to 07:23Z) the top reading's deviation from its own 90 s rolling median has sd 5.1 C (range -28.4 to +19.0) against 0.76 C (middle) and 0.44 C (bottom). The zone's PID duty went from sd 0.019 (the 4 min of dwell before the onset) to **0.109 (peak to peak 0.68)** against 0.029 and 0.016 for the neighbours. The relay edges per hour did not change (79/h top, 119 middle, 109 bottom). 96 reading moves of 5 C or more, all at the top heater's edges.
- **It starts with the first heater OFF above about 946 C, not at a temperature step** (timing still holds on the raw reading; the sizes are the compensated ones). The top heater was on continuously (duty 1.0) from the bring-up until arrival at 06:24:15Z; its first switch-off above 870 C is the 06:29:33Z event. Up to 870 C it opened the heater 300+ times with every step below 1.0 C (largest 10 s change in the whole log for the healthy zones: 1.43 C). So the log shows the disturbance is absent at 870 C and present at 947 C, and says nothing in between. (My earlier "above 949 C" in ATSETTLE_STUDY section 5 was the first off event, not a threshold.)
- **[WITHDRAWN 2026-12-26, measured on the lag-compensated reading; the raw steps are in section 7.1]** **Cycle mean (measured).** If the reading with the heater on is the truth, the cycle mean is only about -0.5 to -0.7 C low (off: 1.2 samples at -10.7 C; after closing: +4.6 C-samples median; per 12-sample window). The on-level of the top reading against the middle zone moved from -2.4 C (before) to +1.4 C (06:29 to 06:50Z) to +2.8 C (06:50Z on): +4 to +5 C that the log cannot attribute (a real change of the kiln, or a bias of the on-level). So the mean is not clearly wrong, but single samples and slopes are useless.
- **Most likely causes (not proven, section 2).** Electrical leakage through insulation that conducts when it is hot, or the thermocouple or its lead touching or lying near the element or its terminal. A slow input filter is excluded (the chip settles in about a second); an open or poor junction does not follow the heater. Cold checks of the kiln that tell them apart are in section 2.2.
- **[WITHDRAWN, simulated with the exaggerated compensated steps; the re-run on the raw model is section 7.6, which withdraws the refusal counts and the three-zone cone claim]** **Can it harm a firing (simulated).** At the real size it changes the cone result by 0.1 to 0.5 cone on a zone that cycles and costs nothing else in a cone 6 firing; it does **not** trip a guard up to 60 C steps; at 100 C steps a firing aborts (guard 1 "heating failed"). The over-temperature guards trip if the peak is within about 25 C of the kiln's maximum temperature setting (guard 5 aborted at a margin of 11 C with a 25 C step, section 3.3; the Pico's S1 would trip after 3 readings above its ceiling, by code reading). **It does spoil the autotune (simulated, one-zone and three-zone): refused results (2 of 4 draws at the cone 6 level, 3 of 4 at the default level on the nominal 3-zone kiln, against 0 of 1 clean), 1 to 2 h longer runs, and on the one-zone kiln a false guard 1 trip ends the cone 6 autotune at 10 h 59 min.**
- **Recommendation (section 5, patch text `data/tcnoise/recommended/`).** Build (a) the detector as a warning that names the zone and says to check its thermocouple (size S to M; **[withdrawn: the "2 min after the onset" and "0 false alarms on 9.5 h" figures were on the compensated signal and on the first rule; section 7.3 and 7.5 hold the current numbers]**) and (c) a result flag for the autotune of that zone (flag only, size S). Do NOT build (b) the control-side filter now: it helps the PID duty and a large-step over-fire in the sim but it cannot rescue the autotune, it touches the PV path of every firing, and a naive blanking freezes the reading and trips guard 8 (shown). Fix the thermocouple instead. Add a margin note: keep the firing peak 30 C or more below `max_temp_c`.

## What is real and what is simulated

| item | source |
| --- | --- |
| step sizes, timing, decay, duty sd, edges per hour, on-level shift, healthy-zone steps (sections 1, 4 replay) | **measured**, the owner's kiln, log read only, `data/tcnoise/real_analysis.txt` (3275 rows to 07:23:24Z) |
| the additive disturbance model | **fitted to the measured rows above**, not a physical model (section 1.4) |
| every firing, autotune, guard and cone result in sections 3 and 4 | **simulated** (host sim on the ownerkiln plant and its one-zone variant, nominal / low / as-run), with the model switched on; not kiln-verified |
| the Pico S1 / S2 / S8 statements | code reading of `firmware/SaftyFW/src/safety_guards.c` and `.h`; the Pico was not simulated with the disturbance |
| causes, cold checks (section 2) | reasoning from the data, the firmware configuration and the thermocouple board schematic; **no electrical measurement exists** |
| the detector on the real log | replay of the exact rule in Python (`docs/sim/tcnoise_detector.py`); the C version in `data/tcnoise/recommended/` passed `arm-none-eabi-gcc -fsyntax-only` only (not run, not in the host test build) |

## 1. What the disturbance looks like (Q1)

Reproduce: `python docs/sim/tcnoise_real.py` (prints everything below), `data/tcnoise/real_analysis.txt`. Zones in the log: z0 top, z1 middle, z2 bottom. The log has one row per about 10.6 s; the relay state is the zone's own heater current at the row (above 5 A).

### 1.1 Step size against temperature and time

Sample after an own relay edge minus the sample before it (so the closing step includes the recovery from the low off sample):

| zone | temperature before | heater opens: mean / largest (n) | heater closes: mean / largest (n) |
| --- | --- | --- | --- |
| top | 0 to 846 C | +0.3 / +0.9 (about 315) | +0.1 / +0.8 (about 316) |
| top | 846 to 940 C | +0.4 / +0.6 (4) | +8.4 / +19.1 (9; these are the recovery samples right after the first off sample, whose "temperature before" is the low reading) |
| top | 940 C and above | **-11.0 / -28.4 (36)** | **+12.1 / +26.4 (31)** |
| middle | 846 to 2000 C | +0.5 / +1.1 | -0.1 / -0.7 (all edges, n 400+) |
| bottom | 940 and above | +0.2 / +0.6 (50) | -0.7 / -1.2 (48) |

Within the disturbed stretch (948 to 956 C, 06:29Z to 07:23Z) the off step shows no dependence on temperature (slope 0.10 C per C) or on time (0.07 C/min). The size is the same at 947 C (06:29:33Z, -9.1 C) and 954 C (-13 to -16 C). The disturbance did not grow or shrink in 54 min: there is no trend to extrapolate.

### 1.2 Sign, state and decay

Sign: the reading goes **down** when the heater opens and **up** when it closes, so it reads LOW while the heater is off and (after the recovery) at or slightly above the trend while it is on. The off sample is a state, not an event: seven of the 35 off runs lasted two samples, and in several the second sample is still low or partly low (-15.5, -3.5, -7.8 C below the last on reading) while in others it has already recovered (+2.3, +0.2). The recovery after closing is +1.6, +1.9, +0.8, +0.3 C (medians) on the next four samples (10 s apart); the first of them sometimes reads +10 to +19 C (06:38:43Z +10.7, 06:46:50Z +13.9, 06:57:59Z +19.0, +25.7 over the off sample), probably because the sample hits the peak of the overshoot. The decay time constant is about 15 s (between 8 and 20 s; the 10 s sampling cannot fix it, a Monte Carlo fit with random phase was not unique). "30 to 40 s until it is gone" is the full return to the trend.

### 1.3 Do other zones' heaters matter?

No effect is visible. Of the 96 top-reading moves of 5 C or more, 82 are in the sample of the top heater's own edge or the one after it. 14 (15 %) are not at any edge visible in the 10 s samples (06:45:46 +8.3 then -6.2 at 06:46:08, 06:48:47 -6.3 / 06:48:57 +9.0, 07:02:55 -8.8 / 07:03:06 +11.0 ...: a pair of opposite moves 10 to 20 s apart, like an off pulse shorter than the sampling; not verified). 49 % of the 96 moves coincide with an edge of the middle or bottom heater, but those two heaters switch so often (119/h and 109/h) that two thirds of all samples contain such an edge: no association. The middle and bottom readings show nothing at any edge (largest 10 s change 1.43 and 1.32 C in the whole log).

### 1.4 The model (default off in the host sims)

State = the zone's own relay (1 s step). Switch `KILN_TCNOISE="zone,A,B,tau[,T0[,seed]]"` of `sim_plant.c` (default off, bit-identical when not set; the sim zone order is 0 bottom, 1 middle, 2 top; the one-zone plant's only zone is 0): relay opens: reading offset = -A (A within +-25 % per edge) at once and for as long as it stays open; relay closes: offset = +B x (0.5 to 1.5) (x4 on one edge in five) and then decays with tau; the offset is scaled by a ramp of the true sensor temperature from T0 to T0+10 C (default T0 940 C). Used values: A 11, B 2.5 (= 0.227 A), tau 15 s, T0 940 C. Checked against the log by arithmetic on the model (10 s sampling, random phase): the off step has mean -11 C (log: -10.7), the four samples after closing have medians of about 1.9 / 1.0 / 0.5 / 0.2 C and means 3.1 / 1.6 / 0.8 / 0.4 (log medians 1.6 / 1.9 / 0.8 / 0.3, means 2.8 / 2.8 / 1.0 / 0.2): good for the first and later samples, about 40 % too low for the second one. Only a handful of edges occur in the sim's one-zone hold, so the sim traces themselves are not a check (5 off edges, mean -6.5 C against the true node). It does NOT reproduce the +10 to +19 C first-sample peaks well, the +4 to +5 C on-level shift, or the physical mechanism; bigger A (25 to 100) stands for "what if it grows". Relay-driven, the effect appears only on a zone whose relay actually cycles: in the sim's cone 6 firing the top zone is saturated (duty 1.0, cone error -0.89) so noise on it changes nothing; the zone that cycles there is the middle one, so the closed loop rows use the middle zone. This matches the real kiln, where the top heater was also continuously on until it reached its level.

## 2. Causes (Q2)

### 2.1 What the firmware and the board do

- MAX31856 setup (`firmware/KilnFW/App/drivers/hw/MAX31856.c` `MAX31856_config_default`): type K, `THERMO_AVG_1` (one sample per conversion, no averaging), 60 Hz filter, open-circuit detection mode 1, auto-convert chosen by Kconfig `KILNCTL_THERMO_DEFAULT_AUTO_CONVERT`. A conversion takes of the order of 100 to 150 ms; the chip has no slow filter. So a slow common-mode rejection or "averaging that drains slowly" cannot make a 15 s tail: the chip follows an input step within about a second.
- Thermocouple board (`hardware/ThermocoupleBoard/Thermocouple.kicad_sch`, read only): per channel ferrite beads (1.8 kOhm at 100 MHz), 2.2 kOhm resistors, 10 nF and 100 nF capacitors, a NUP2105L protection diode pair, one MAX31856 per channel. I did not trace which resistor sits in which lead. The series resistance matters for leakage: 10 C of K type is about 0.41 mV, which 4.4 kOhm turns around with about 90 nA. Hot ceramic leaks far more than that between a heater at 240 V and a thermocouple lead.
- Existing software that sees such readings: `tc_reading_hold.c` holds a fall of 50 C or more in 5 s (not reached by 11 to 28 C); `profile_executor_ridethru.c tcstep` notice needs 25 C that persists 60 s (never fires); `tc_lag_comp.h` treats a 1 s jump above `TC_LAG_COMP_GLITCH_C` (10 C) as a glitch and resets its lead filter if it persists (by code reading: about half of the real off steps are above 10 C, so a lag-compensated zone re-bases its derivative at those edges).

### 2.2 Which causes fit

| cause | fits | does not fit |
| --- | --- | --- |
| leakage through insulation that conducts when hot (ceramic, fibre, dust) between the element or its terminal and the thermocouple wire or tube | appears only hot (none at 870 C, 10 to 20 C at 947 C: a steep temperature dependence, as for insulation resistance); present only while that heater is energised; the sign is the same at every edge | the 15 s tail is slow for a purely electrical effect (a thermal part or a capacitive part would add it) |
| thermocouple, tube or lead touching or very near the element (or its lug), so the bead really follows the element's temperature and heater-current pickup | a bead at the element reads hotter when the element is on and cools in seconds when it is off, giving the tail (a thin element and a small bead have a time constant of seconds); would be local to one zone | radiation alone scales as T^4 and would grow by about 1.4 from 850 to 950 C, not from below 1 C to 11 C; so it needs touching/near-contact or leakage on top |
| a common-mode voltage step (heater supply coupling) rejected slowly by the input filter and averaging | fits only an immediate step | the chip's filter is ms to 1 s with 1-sample average; a 15 s tail is not from the chip; and nothing was seen from 0 to 870 C with the same heater switching 200 times |
| an open or poor junction or connection | would give noise or a drift | does not follow the heater's own edges in sign and timing, and the other zones' edges do nothing |

I rank (1) leakage plus thermal contact near the element, (2) touching or very near the element, (3) a coupling of the heater's supply into the lead (pickup) that is made large only by a hot insulator. The log cannot separate them. It does show: the cause sits in the top zone's thermocouple path or its place in the kiln, not in the controller (middle and bottom channels on the same board are clean, and the disturbance follows only the top relay).

### 2.3 Checks on the cold kiln, simply (for the owner)

1. **Look.** With the kiln cold and unplugged, look at where the top thermocouple's tube, bead and wires pass relative to the top zone's heating element, its brick groove and its terminals. A bead, tube or bare wire touching or within a finger-width of an element coil or a terminal is the most likely culprit. Compare with the middle and bottom ones. A cracked tube or ceramic bead is also worth seeing. This check separates "touching the element" from the rest.
2. **Resistance to the shell and to the element (kiln cold, unplugged, power cord out).** With a multimeter on ohms, measure from each thermocouple wire to the kiln's metal shell and to each top-zone element terminal: it should read open (no reading, megohms). A reading in the kilo- or low megohm range is a leakage path (dirt, damp, cracked insulator). If it reads open when cold the fault may still appear hot: leakage that only exists above 900 C cannot show on a cold test, so a cold pass does not clear it. A hot measurement could show it, but it means working at mains terminals beside a hot kiln: leave that to an electrician, with the kiln unplugged or its breaker off, and use the swap test (4) instead. This check tells "leakage" from "touching" only if it finds a path; a cold pass proves nothing.
3. **Thermocouple resistance (cold).** Across the two wires of each thermocouple, with the wires disconnected from the controller: a few ohms for a short run, the same order for all three. A much higher value, or one that jumps when you wiggle the wires or the plug, is a poor junction or connection. This check tells "poor junction" from the rest.
4. **Swap test.** Swap the top thermocouple's connection with the middle one (or swap the two thermocouples in the kiln) and run a hold above 950 C with the heaters cycling. If the disturbance goes to the middle zone's reading it is the thermocouple, its tube and where it sits, or the heater beside it; if it stays on the top zone's reading with the other thermocouple it is the zone's input channel or its wiring. This is the check that separates "thermocouple/installation" from "board/wiring".
5. **Routing.** Is the thermocouple lead lying along, tied to, or crossing the power wires of the top heater or its relay terminals? Move it clear (a hand-width, crossing at right angles) and use the swap test again. This separates pickup from leakage.

## 3. What it does in simulation (Q3)

**[WITHDRAWN 2026-12-26: every table and number in 3.1, 3.2 and 3.3 used the additive model fitted to the lag-compensated steps (amplitudes 2 to 2.6 times too large, with a decay the raw reading does not have). Only section 7.6 (the raw two-level model) stands; where it disagrees, 7.6 wins. The tables below stay as the record of what was run.]**

All rows: ownerkiln plant (`docs/sim/OWNERKILN_MODEL.md`), host sim, noise model on the zone that cycles, **simulated**. Autotune rows are one deterministic draw unless stated (the autotune is sensitive: even a 1.7 C amplitude moved a result). Run files: `data/tcnoise/at_rows*.txt`, `results/*.txt`, scripts `run_rows.sh`, `run_at.sh`, `run_at_seeds.sh`, `fire_matrix.py`.

### 3.1 Firing accuracy at cone 6 and the PID duty

Gains from the NOISE-FREE autotune of the same plant, cone 6 profile through the real executor (`sim_realexec`).

| plant, disturbed zone | step A (C) | result | cone error bottom / mid / top | run |
| --- | --- | --- | --- | --- |
| 3 zones nominal, none | - | finished | -0.09 / +0.03 / -0.89 | 16 h 23 |
| 3 zones, top (zone 2, saturated at cone 6) | 11 to 100 | identical to none (the relay never cycles) | -0.09 / +0.03 / -0.89 | 16 h 23 |
| 3 zones, middle | 11 (4 draws) | finished | -0.05 / **+0.15** / -0.79 (draws: +0.15, +0.17, +0.15, +0.15) | 15 h 42 to 16 h 10 |
| 3 zones, middle | 25 | finished | +0.26 / **+0.52** / -0.28 | 14 h 00 |
| 3 zones, middle | 40 | finished | +0.14 / **+0.50** / -0.43 | 13 h 06 |
| 3 zones, middle | 60 | finished | -0.06 / **+0.30** / -0.62 | 13 h 05 |
| 3 zones, middle | 100 | **aborted**, guard 1 heating failed (4 trips) | -6.5 / -5.8 / -6.6 | 10 h 00 |
| 3 zones, bottom | 11 / 25 / 40 / 60 | finished | bottom -0.15 / -0.09 / +0.06 / -0.08 | 16 h 14 to 17 h 10 |
| 3 zones, bottom | 100 | **aborted** (trip list empty, run faulted) | -6.5 / -6.5 / -7.1 | 10 h 54 |
| one zone nominal (TC top), none | - | finished | +0.34 at the thermocouple | 10 h 45 |
| one zone | 11 / 25 / 40 / 60 | finished | +0.19 / +0.14 / +0.16 / +0.14 | 10 h 37 to 10 h 34 |
| one zone | 100 | **aborted**, guard 1 heating failed (8 h 39) | -7.11 | 8 h 39 |

The extra over-fire is mainly the cycle mean being low (the reading is low while the heater is off, so the PID drives harder). A step up to 60 C costs at most +0.5 cone on a cycling zone and at the same time shortens the run (the over-fired zone finishes sooner). The abort comes between 60 and 100 C (not bisected). Over-fire of the as-run plant is not touched: its zones peak at 910 C, below the disturbance threshold.

PID duty swing and relay switching (final hold only, `data/tcnoise/hold_stats_*.md`; PID duty sd over the 10 s rows; relay edges per hour over the whole firing):

| 3 zones, middle zone | none | A 11 | A 25 | A 40 | A 60 |
| --- | --- | --- | --- | --- | --- |
| PID duty sd | 0.214 | 0.263 | 0.220 | 0.335 | 0.314 |
| reading minus true node, sd (C) | 1.62 | 4.48 | 11.97 | 16.58 | 28.87 |
| relay edges per hour | 117 | 110 | 97 | 92 | 93 |

One zone: PID duty sd 0.038 (none), 0.043, 0.043, 0.040, 0.041 (A 11 / 25 / 40 / 60); relay edges per hour 58, 55, 55, 54, 54. So switching does not increase (it falls a little, because the PID drives the zone harder and stays on longer), and in the sim the duty swing rises less than on the real kiln, where it rose from sd 0.019 to 0.109 (x5.7) because the real top zone has Kp 0.0196 x reading sd 5.1 C = 0.10 as predicted; the sim's middle zone has Kp 0.0069. Rule of thumb for a zone: duty sd about Kp x reading sd (measured on the real kiln: 0.0182 x 5.2 = 0.095 against 0.109).

### 3.2 Autotune (settle, dwell fit, gains, relay test)

Nominal 3 zones, noise (A 11) on the top zone (sim zone 2, which cycles during the autotune dwell):

| draw | cone 6 level (T_test 976 C) | default level (948.5 C) |
| --- | --- | --- |
| clean | stored on request, 13 h 38, gains bottom / mid / top 0.0183/4213; 0.0069/15449; 0.0196/3395 | stored on request, 14 h 32, 0.0182/4004; 0.0066/14703; 0.0198/3873 |
| noise seed 77 | **REFUSED** x3 "dwell ended at the 4 h maximum without settling: flagged not soaked", 15 h 34 | **REFUSED** "the zones did not settle within 4 h ... no dwell result", 12 h 39 |
| noise seed 5 | **REFUSED**, 16 h (whole-run limit) | **REFUSED**, 16 h |
| noise seed 9 | stored, 15 h 40, 0.0186/4113; 0.0062/17310; 0.0197/3354 | **REFUSED**, 16 h |
| noise seed 13 | stored, 15 h 35, 0.0187/4087; 0.0062/17471; 0.0197/3362 | stored, 15 h 59, 0.0183/3958; 0.0058/16967; 0.0202/3770 |

So with the real-size disturbance the autotune is refused in 2 of 4 draws at the cone 6 level and 3 of 4 at the default level, against 0 of 1 clean; when it is stored it ends 1.0 to 2.0 h later and the gains move little: the noisy (top) zone's Kp/Ti 0.0197/3354 against 0.0196/3395 (+0.5 % / -1 %), the bottom's Kp +2 %, Ti -2 %, and the middle zone's Kp -10 % and Ti +12 % (0.0069/15449 to 0.0062/17310), because the three zones are fitted together. Larger steps: A 25 and 40 refused in every row (cone 6 and default). Smaller: A 0.5 stored in 2 of 2 draws with gains within 1 %. A 1.7 (the residual of the filter in section 4) stored 1 of 3 at the cone 6 level (2 refused) and the default level returned QUICK (not storable) in 3 of 3, against stored on request clean: so I could not show that the autotune recovers when the disturbance is small; the clean-plant autotune is itself sensitive (the low plant is refused clean at both levels, stored with noise 11 at the cone 6 level: noise can also change a refused row into a stored one; nothing here is a statistical claim, the draws are 4 at most). As-run plant: unchanged (T_test 887 and 779 C, below the onset; results identical to clean).

Why refused: the settle needs every zone's 5 min mean within 1.5 C of T_test for 5 min and the dwell needs a stationary hold duty (ATSETTLE_STUDY); a zone whose reading has sd 4 to 5 C per sample and a PID duty that swings by +-0.1 does not hold that (inferred from the stop reasons "not soaked" and "no dwell result", I did not log the band statistics). The relay test did not run on the noisy zone in any of these rows (the clean default row ran it: "relay measured: four settled cycles"); what the relay test would do on a disturbed zone is NOT measured. The real kiln has not reached it.

One-zone nominal plant (its only thermocouple disturbed, A 11): the cone 6 autotune **ends with a guard 1 trip at 10 h 59 min** ("G1 heating failed: heating but rose only -5.36 C in 5.0 min (need >= 2.50 C)"), nothing stored; the default-level autotune finishes with no dwell result, REFUSED, peak 970 C against 954 clean (a 16 C over-shoot of the level). Larger steps: A 25 trips at 11 h 49, A 40 at 12 h 11. A 1.7: finishes, gains 0.0167/4898 against 0.0168/4881 clean. This is the autotune's `REAL` guard mode (the first guard event ends the run): a momentary reading disturbance **does** end an autotune today, against the owner rule that a momentary thermocouple disturbance never faults a kiln (the autotune's guard policy is stricter than a firing's: the one-zone firings with the same disturbance finish).

### 3.3 Guards

By measurement in the sim (A step on the thermocouple the guard sees; guard 5 and guard 1 are ESP guards, raw reading):

- Firing, any plant, A up to 60: **0 guard events** in every row of section 3.1.
- A 100: guard 1 "heating failed" aborts the firing (3-zone middle, 3-zone bottom, one-zone).
- Guard 5 (raw + lead above `max_temp_c`), one-zone, true peak 1214 C, A 11 and 25: with `max_temp_c` 1240 (margin 26 C): no trip for either; with 1225 (margin 11 C): A 11 (spikes up to about +15 C in this model) finished, **A 25 aborted at 10 h 31 min** ("1235.9 C >= max_temp_c 1225.0 C"). The real kiln's largest excess over its trend was +19 C (06:57:59Z the reading reached 975 C against a trend near 957). So any firing whose peak is within about 20 to 25 C of `max_temp_c` is exposed; the owner kiln (peak 1222 against 1355) is not.
- Guard 7/8 (frozen): not tripped by the disturbance; tripped by an over-long blanking filter (section 4, shown).
- tcstep notice, tc_reading_hold: not triggered (below their 25 C persist and 50 C fall thresholds).
- Pico (code reading, not simulated): S1 trips on 3 consecutive readings above `abs_max_temp_c` (300 ms) over the hottest working thermocouple, so a +19 C spike lasting 10 to 40 s trips it when the true temperature is within 19 to 26 C of the ceiling (the owner decision puts that ceiling at or above `max_temp_c`); S2 needs 75 C over the setpoint for 120 s (not reached); S10 200 C for 300 s (warn only); S8 (rate) ships disabled. A rate guard on the Pico would see 10 to 28 C per sample: if the owner ever enables S8, set its rate above 30 C per 10 s or it trips on this disturbance.

Real kiln: no guard fired in the 54 min logged, the firing hold ran at 954 to 957 C with the real duty 0.7 to 0.75 for the top zone; the top reached 975 C once at the closing of its heater (peak +19 over the trend).

## 4. Candidates (Q4)

### 4.1 (a) Detector

Rule (10 s samples = the existing tcstep shared clock; code `data/tcnoise/recommended/tc_noise_detect.c`, reference `docs/sim/tcnoise_detector.py`): a sample is a qualifying event when the reading moved 5 C or more from the previous sample, the zone's own relay changed in this sample or the one before, and the sign fits (opens: down, closes: up, the sample after an edge: up). 3 events inside 30 min latch the zone for the firing: a warning naming the zone ("Zone N thermocouple reading jumps when the zone's heater switches; check its thermocouple, tube and wiring (cold)"), advice only.

Threshold basis: the fastest real rise is 6.5 C/min = 1.1 C per 10 s (measured on the owner's kiln 2026-12-19, cold, full power) and the largest healthy 10 s change in 9.5 h of the three real zones is 1.43 C, so 5 C is 4.5 times the fastest physical rate and 3.5 times the largest healthy change (scale with the zone's max ramp for fast kilns: `tc_noise_dmin_c`).

| replay | result |
| --- | --- |
| real log, top zone | **first latch 06:31:30Z, 1 min 57 s after the first big edge** (three events: 06:29:33, 06:29:44, 06:31:30) |
| real log, middle and bottom zone (9.5 h, 400+ edges each) | no latch (0 false alarms) |
| sim, noise-free (3-zone and one-zone traces) | no latch, 0 of 3 + 1 zones |
| sim, noise on a cycling zone, A 11 to 60 | latched in every row (7.0 to 7.1 h on the middle zone, 8.5 h one-zone at the first cycling above 940 C; first off edge above the onset) |
| sim, noise on the saturated top zone | nothing to detect: the relay never cycles, the disturbance has no effect either |
| sim, A 100 | not latched in the one-zone and 3-zone-middle rows (the firing had already aborted) |

Not tested: false alarms on a faulted thermocouple (a flapping connector that jumps with relay edges would latch, which is the right warning), on lid events (a lid moves every zone and is not tied to one zone's relay edges; one lid event is 2 events, 3 are needed), on a kiln with a heater window shorter than 10 s (the relay state at the sample may then hide an edge: the rule needs a relay window of 30 s or more; the executor's minimum on/off is 10 s, so with very short windows it will rarely latch and never false-latch).

### 4.2 (b) Control-side filter, used only when the detector is latched

Offline on the real reading (`docs/sim/tcnoise_filters.py`, `data/tcnoise/filters_real.txt`; PV minus the zone's own slow trend over 06:30Z to the end; predicted PID duty sd = Kp 0.0182 x PV sd):

| filter | PV - trend sd (C) | mean (C) | min / max (C) | predicted duty sd | lag on a 3 C/min ramp (s) |
| --- | --- | --- | --- | --- | --- |
| raw | 5.21 | -0.41 | -17.1 / +19.6 | 0.095 | 0 |
| median 7 (70 s) | 1.25 | +0.26 | -1.8 / +4.9 | 0.023 | 30 |
| mean over a 120 s window | 1.68 | -0.60 | -3.5 / +4.0 | 0.030 | 55 |
| slew limit 1 C per 10 s | 1.21 | +0.12 | -3.1 / +4.0 | 0.022 | 0 |
| slew limit 2 C per 10 s | 1.67 | +0.04 | -4.8 / +5.0 | 0.030 | 0 |
| hold 40 s after an own edge | 1.62 | +0.02 | -9.4 / +11.1 | 0.030 | 0 |
| hold 50 s after an edge, then slew 2 | 0.79 | +0.28 | -1.8 / +4.9 | 0.014 | 0 |

A slew limit derived from the zone's fastest physical rate (0.15 C/s = 1.5 C per 10 s, above the 6.5 C/min cold full-power rate of 0.108 C/s) removes the disturbance without lag on any real ramp and needs no relay information. In the closed loop (prototype `RX_TCNFILT` in `sim_realexec.c`, active from 900 C, applied to the reading the executor uses for PID **and ESP guards**: in the real design only the PID value would be filtered):

| row | raw | slew 0.15 C/s |
| --- | --- | --- |
| 3 zones middle, A 11 | cone mid +0.15, 15 h 42 | +0.15, 15 h 50 |
| 3 zones middle, A 25 | +0.52, 14 h 00 | +0.19, 15 h 45 |
| 3 zones middle, A 60 | +0.30, 13 h 05 | +0.19, 15 h 50 |
| 3 zones middle, A 100 | aborted 10 h 00 | aborted 7 h 33 (guard 1) |
| one zone, A 11 / 25 / 60 / 100 | +0.19 / +0.14 / +0.14 / aborted | +0.16 / +0.15 / +0.13 / **+0.11 finished** |
| PID duty sd, middle A 11 / 25 / 60 | 0.263 / 0.220 / 0.314 | 0.185 / 0.196 / 0.195 (none: 0.214) |
| reading minus true node sd, middle A 25 | 11.97 | 1.02 |

The first version of the prototype (hold the reading 50 s after every own edge, `results/fire_matrix_filter_blank50_frozen.txt`) **froze the reading and ended every firing with guard 8 "reading unchanged"** (the middle zone switches faster than every 50 s; guard 8 is working as designed). So a hold after an edge is not safe; the slew limiter is. With the filter every sim row with A 25 to 60 finished, A 100 still aborts in the 3-zone row.

**Guards stay raw.** Reason: the filter delays a real fast rise by (excess / 0.15 C/s) (100 C takes 11 min) so an ESP-side guard on the filtered value would act later; a real thermocouple fault must be seen at once. In the prototype the guards saw the filtered value and still nothing was missed, but I did not run real fault rows with the filter on (a step, frozen or dropout fault): **not shown**, so the design keeps `raw_c` for every guard (the thermal guard inputs already take `raw_c` and `lead_c` in `profile_executor.c`, the PID takes `actual_c`; a few helpers (drift, ramp lock, arrival, guard 4's offset) use `actual_c` and need review before a latched zone's `actual_c` may differ from the reading), and the Pico reads raw by construction. Where the filter must sit: before `tc_lag_comp_step` (so the lead filter does not differentiate the steps), only on `zr->actual_c`, only while the detector is latched, so a healthy kiln is bit-identical (to be proven by a host test).

### 4.3 (c) Autotune result flag

Today a REFUSED zone refuses the whole set ("REFUSED zone = nothing is saved", `docs/sim/OWNERKILN_MODEL.md`), so "refuse only the noisy zone" would not store the other zones' gains either. The stored sets in section 3.2 are good (the noisy zone's gains within 1 %; the middle zone's gains up to 10 to 13 % off). So flag, do not refuse: a result flag `tc_disturbed` on the zone whose detector latched during the run (the engine takes readings from the same `thermo_channels_read`, the detector runs on its own 10 s sample clock and its relay state), a warning in the result text naming the zone, and `storable` unchanged. A filter for the autotune is not recommended: the identification should see the honest reading, and the sim does not show that a filter would rescue it (A 1.7 still moved results).

## 5. Recommendation

1. **Fix the thermocouple first** (section 2.3): it is the only thing that removes the disturbance from the autotune and from the Pico's S1 exposure. The sim shows an autotune on the disturbed kiln is refused or ended by guard 1 in most draws.
2. **Build (a) + (c): optional, size S to M**: `tc_noise_detect.c/.h` (pure core, about 90 lines), a call next to `tcstep_tick` (profile_executor_ridethru.c), a per-zone latch kept in the zone runtime, a run-card/web warning that names the zone and the advice (like `tc_step_c`), and for the autotune the `tc_disturbed` result flag (one name table entry in `dashboard_autotune_http.c k_az_res_flag_names` plus `autotune_engine.h`). Safe: advice only, no reading changes, no gate, a healthy kiln unchanged. **[Withdrawn: "2 min after the onset" was the compensated-signal replay; the raw replay is in section 7.3.]**
3. **Do not build (b) now.** In the sim it removes the extra over-fire (+0.5 to +0.19 cone) and the duty swing but it touches the PID value of every firing on a latched zone, a real fault could be hidden for minutes if a guard were ever fed the filtered value, and it does not rescue the autotune. If it is ever built: slew 0.15 C/s (not a hold), only on the PID value, only when latched, guards raw. Patch text: `recommended_change.patch.txt`.
4. **Margin note**: keep the firing peak at least 30 C below `max_temp_c`, and note in the wizard/limits help that a disturbed thermocouple can reach +20 C.
5. Owner decisions are not needed for 1 to 3 (advice only); the autotune's strict guard mode versus "a momentary disturbance never faults a kiln" (3.2, one-zone) is a policy question to ask when the owner asks for questions.

Tests the recommended change needs: `data/tcnoise/recommended/test_tc_noise_detect.c.txt` (about 15 checks: latching, 6 C and 4 C bounds, healthy ramp, steps off the edge, the 30 min window, a lone lid-like step, latch lifetime, dmin, slew), a host test that the zone runtime with no latch is bit-identical (the same firing with and without the detector: hash of the run record), a result-flag test in `test_autotune_engine_prestart`, and a negative test of each with `tools/negtest.ps1` (change `TCN_D_MIN_C` to 15, `TCN_N_EV` to 1, drop the sign check, drop the edge condition: each must fail a named test). Not done here: no negtest run (nothing is in the build), no C compile or run, no Pico simulation.

## 7. Correction 2026-12-26: the raw signal, the rebuilt rule and the re-run simulations

### 7.1 Which signal (verified)
`readings.csv` column `z0_temp_c` is `actual_c`, the compensated value (tube lag `tc_sheath_tau_s` 60 s: `actual = raw + tc_lag_corr_cc/100`). The raw value the executor, the guards and the detector get is `actual_c - tc_lag_corr_cc/100`, per zone under `exec.zones` in `logs/kiln_runs/autotune_2026-12-25/poll.jsonl` (read only; 3865 rows, extract `data/tcnoise/raw_cols.csv`, script in section 6). The raw reading steps within one 10 s sample at the heater's edge and then stays flat (06:57:48Z 945.2 off, 06:57:59Z 955.66 on, then 955.75, 955.79, 955.88): a two-level offset. Median size of the raw step across a relay flip (consecutive rows, top zone), per half hour:

| half hour (UTC) | raw median \|step\| | compensated median \|step\| | raw off / on medians | largest raw |
|---|---|---|---|---|
| to 05:30 | 0.1 to 0.6 (climb) | | | 1 |
| 06:00 | 1.8 | 4.7 | -1.7 / +1.9 | 4 |
| 06:30 | 6.7 | 12.6 | -7.0 / +5.4 | 12 |
| 07:00 | 4.0 | 10.0 | -4.4 / +3.3 | 27 |
| 07:30 | 4.1 | 10.3 | -4.8 / +3.6 | 26 |
| 08:00 | 2.2 | 5.8 | -2.8 / +2.0 | 5 |
| 08:30 | 1.3 | 3.4 | -1.5 / +1.1 | 3 |

The off medians agree with the review's figures (-1.9, -7.1, -4.5, -4.9, -2.9, -1.5); my on medians are smaller (+1.9, +5.4, +3.3, +3.6, +2.0, +1.1 against +2.6, +8.3, +5.3, +5.8, +3.0, +1.7): I take the difference of the two rows around the flip, which includes the climb of a few tenths and may differ from the review's way of picking the sample; I did not resolve it. The middle zone's medians are within 0.2 C from 06:30Z (largest 1 C), the bottom zone's within 0.3 C. The compensation makes the step 1.9 to 2.6 times larger (last column of the earlier table is the compensated number the earlier study used). The step shrank at an almost constant temperature (947 to 950 C): it is not a temperature step. Which of the two levels is the true temperature is unknown.

### 7.2 The rule (4.1 replaced; revised after review 2026-12-26)
See the header of `tc_noise_detect.h`. Per own relay edge on the 1 s signal: mean of the raw reading from 6 s before it (not earlier than 6 s after the edge before it) against the mean from 6 s after it to 14 s after it (or to the next own edge, at least 8 s), minus the trend measured before the edge; both sides must be flat (spread at most half the step plus 0.5 C); the step must reach the limit of that edge with the edge's sign (or consistently the opposite sign); three events of one sign inside 30 minutes latch, unless isolated jumps away from the edges are at least half as many as the events, or the reading also steps at another zone's edges standing alone (the veto). The late after-window lets a step that arrives up to 3 s after the edge and settles with a 3 s time constant finish before it is judged (the first version started 2 s after the edge and latched within 10 min in only 4 of 40 draws at 07:30Z and 9 to 18 of 40 at 06:29Z once the step came 1 s or more late).

Limit of an edge: the larger of (1) 3 C, four times the zone's fastest healthy rise per 10 s, and (2) three times 10 s of the slope measured just before the edge. The healthy rise is the larger of the configured max ramp and a MEASURED rise, and the measured rise is bounded: it expires (six 5 min buckets, only the last 30 min count), counts at most twice the configured max ramp, and is learned only with the heater on, at least 11 s after an own edge (the fault's own tail: 3 s time constant plus 2 s latency) and not within 10 min after a fall faster than 0.3 C/s (a door opening, the fault's own falling step). The first version kept the whole-firing maximum, which only rose: a normal climb gave 12.1 C (middle) and 8.9 C (top) instead of 3.3 C at 300 C/h, a 60 s door opening with a smooth recovery (20, 50, 100 C) gave 14, 36 and 71 C, the fault's own tail raised it too, and on the real log it reached about 80 C: the detector went blind. **The earlier sentence "a door opening cannot raise the limit" was wrong and is withdrawn** (rises only does not help: the recovery after the dip is a rise). The slope term (2) is local to the edge and learns nothing; it is there because a fast small kiln, or a thermocouple close to the element, answers its heater with a change of slope, which shows as a step of about that change times 10 s at every edge; with the bounded rise alone two healthy presets (`size_20min_1z`, `small_tau60_pwr1p5`) were flagged. Blind spot: an edge needs about 8 s of the new level and 7 s of the old one, so an on or off time under about 7 s is not evaluated at either of its edges (duty under about 12 or over 88 percent in a 60 s window): the detector neither warns nor counts those edges. **Known limit (accepted): a fault that starts while the heater is on with a slow transition (several seconds) can be learned as a healthy rise before the first own edge after it, and is then found only when that measurement expires, about 30 min later.** The sampling reset (a pause, one invalid reading) stamps `hold_t`: nothing is learned from a stretch that began less than 11 s after it, because the edge before the reset is unknown (without it the fault's own step was learned and the latch came after 1874 s instead of 116 s). Other zones' edges close to an own edge do not disqualify it (the owner kiln's three zones switch within seconds of each other). The old single-zone relay autotune (`autotune_engine.c`) has NO detector and sets no `tc_disturbed` flag; only the all-zones autotune and the executor have one.

### 7.3 Detection on the real raw log
The real raw extract (`test_tc_noise_real_extract.h`, 934 rows) rebuilt at the production tick of 1 s (`test_tc_noise_detect.c`, `replay_1s`): readings between the 10 s rows interpolated, the edge of every relay on a random second inside its row, a relay change is a step that starts 0, 1, 2 or 3 s after the edge and settles instantly or with a 3 s time constant; 40 draws per cell, fixed seeds. The earlier 10 s-row replay (150 / 323 / 95 s) fed the detector through a slow-caller branch that production never takes and is replaced.

| start | step delay (s) | top latched within 10 min | median seconds to latch | middle / bottom latched |
|---|---|---|---|---|
| 06:29Z | 0 to 3, tau 0 and 3 s | 40 of 40 in every cell | 159 | 0 / 0 |
| 07:30Z | 0 to 3, tau 0 and 3 s | 39 of 40 in every cell | 92 | 0 / 0 |
| 08:00Z | 0 to 3, tau 0 and 3 s | 40 of 40 in every cell | 100 | 0 / 0 |

The "2 min after the onset" and "06:33:47Z" figures were on the compensated signal and are withdrawn. At 1.5 C steps (the end of the shrink) the detector is silent by design (limit 3 C).

### 7.4 Phase and duty table
Step 6 C, ramp 0.02 C/s, noise 0.2 C, 60 phases each, heater window 60 s and 120 s, relay minimum on and off time 8 s and 12 s (shorter times are blind, see 7.2); minutes the slowest of the 60 phases needs to latch (the first version used minimum times of 2 and 10 s):

```
period minon  d=.05 .10 .15 .20 .30 .50 .65 .80 .90 .95
    60     8     3    3    3    3    3    2    2    3    3    3
    60    12     3    3    3    3    3    2    2    3    3    3
   120     8     5    5    5    4    4    4    4    4    5    5
   120    12     5    5    5    4    4    4    4    4    5    5
```
An on or off time of 1 s or 5 s is not evaluated (no latch, no claim); at 7 s only the edge whose before-side has two readings counts, and it still latches.

### 7.5 False alarms
sim_at_e3q, 26 presets, 5 seeds (relay phase): 0 flagged runs; largest step / limit 0.81 (small_tau60_pwr1p5), 0.73 (size_20min_1z), 0.60 (size_90min_3z), 0.48 (small_tau60_pwr0p7), 0.47 (asym_unc_power70), 0.43 (small_tau30_pwr0p7); 0 own events in any run (final rule, slope allowance 3 x 10 s, 2026-12-26; with 2 x 10 s the two largest were 1.22 and 1.10); 8 presets evaluate no edge at all in the relay phase (0.00: small_tau15, small_tau15_b20, small_tau30_b50, small_tau30_pwr1p5, hold_0p86, hold_1p10, hold_1p20, hold_1p10_6h). The limit is no longer inflated by a whole-firing maximum, so these margins are smaller than the earlier ones (0.45, 0.29, 0.18 and 0.10 to 0.16): the two small kilns now have a margin of about 20 to 30 percent; before the slope allowance went from 2 to 3 they had single own events (1.22 and 1.10). Executor: the sim_realexec self-check rows now FAIL on a latch (`rx_sc_true("no TCNOISE latch ...")`; the first version only printed it in the report of a single row, which gated nothing). Healthy c6h10 at max ramp 300 C/h: largest step / limit bottom 0.26, middle 0.51, top 0.53 (before the fixes 0.12 / 0.11 / 0.15 because the limit was inflated); raw output `data/tcnoise/c6h10_matrix_review.txt`. Core unit tests: smooth healthy response 0.23; a fast small kiln (1 C/s climb, 3 s response) limit 39.9 C and step / limit 0.00; a bare fast kiln with no max ramp set, 20 noise seeds: 0 latched; reading noise sd 0.2 C and one-second 8 C spikes at 4 and 15 an hour, 3 s pulses at 15 an hour: 0 false latches in 120 one-hour runs each; door openings of 20, 50 and 100 C alone: no latch, and a 6 C fault starting 40 min after each one latches 74 s after its start (max ramp 300 C/h and not set). Known limit, accepted: random 8 C level shifts of 6 to 40 s with busy neighbours latch 5 of 200 one-hour runs (a level shift of that length at an own edge looks like the fault).

### 7.6 Simulations re-run on the raw model

**Reproducibility: the raw outputs behind the autotune table below (rows of `run_level_rows.sh`) were not kept in the repository; only the script, the model switch and the numbers here are. The table is therefore NOT reproducible from the repository without re-running the script, and the draws are few. The executor lines at the end of this section are reproducible (`c6h10_matrix_review.txt`).**
Model (`sim_plant.c`, `KILN_TCNOISE_LEVEL="zone,H0,H1,decay_s,T0,seed"`, rows `data/tcnoise/run_level_rows.sh`): the raw reading is H(t) higher while the zone's own relay is closed, exact while open, applied before the lag compensation; H falls linearly from H0 to H1 in 7200 s from the onset (sensor 940 C) or stays constant; each edge draws a scale of 0.75 to 1.25. ownerkiln nominal, sensor on, three zones (top disturbed) and one zone; "cone 6" and "default" are the two autotune levels (default level 948.5 C).

Three zones, autotune result kinds and run time (noise off: cone 6 SKIPPED 13 h 38 min T_test 976 C; default SKIPPED 14 h 32 min):

| noise on the top thermocouple | cone 6 level | default level |
|---|---|---|
| 8 C falling to 1.5 C, draws 1 to 6 | 6 of 6 SKIPPED as without noise (13 h 49 min to 15 h 17 min, T_test 991 to 992 C); never flagged (the shrunk step is below the limit by the time of the relay) | draws 1, 2: SKIPPED as without; draws 3, 4: REFUSED (not soaked); draws 5, 6: QUICK |
| constant 5 C | QUICK, flagged | QUICK, flagged |
| constant 8 C (2 draws) | QUICK (one flagged) | QUICK, flagged |
| constant 15 C (2 draws) | draw 1: guard 1 trip at 9 h 08 min on zone 3 (NONE); draw 2: QUICK, flagged | QUICK, flagged |
| constant 25 C | QUICK | REFUSED (not soaked) |

One zone (top thermocouple; noise off: SKIPPED at both levels, cone 6 firing +0.34): 8 to 1.5 C, 3 draws: QUICK at both levels, no trip; cone 6 firing +0.22 (draw 1). Constant 8, 15 and 25 C: guard 1 "heating failed" trip at the cone 6 level in 3 of 3 draws (at 11 h 10 min, 12 h 00 min and 12 h 16 min), the default level QUICK. Cone 6 firing with the gains of those runs, cone error at the top thermocouple's true node: three zones, top -0.89 without noise, -0.82 with the falling noise, -0.75 with constant 8 C, -0.87 with constant 15 C (the other two zones within 0.15 cone of the noise-off row); one zone: +0.34 without, +0.22, -0.36 (8 C), -0.93 (15 C).

Executor-side detection (sim_realexec row c6h10, max ramp 300 C/h, level noise from 900 C, `data/tcnoise/c6h10_matrix_review.txt`). First version: 8 C constant on the top zone did NOT latch (step / limit 1.14, single events only: **the earlier explanation "the limit of that row is above the step" was wrong; the limit had been inflated to about 7 C by the whole-firing maximum of the healthy rise, with the configured ramp 300 C/h the limit should have been 3.3 C**), and only 1 of 6 rows latched. After the fixes all six latch (largest step / limit, noise zone: middle 5 C 1.80, 8 C 3.89, falling 2.58; top 5 C 2.65, 8 C 4.16, falling 2.80), the other zones stay quiet (bottom 0.26; the top zone 0.81 at most when the middle is disturbed, the middle 0.52 when the top is (1.75 with the 8 C constant model: single events, never a latch)), healthy 0 latched. The falling 8 to 1.5 C model latches here because its level is still above the limit for hours of this 9 h firing. The tube-study harness has no executor detector (its fake executor), so the flags in the table come from the relay phase's instance; a cone 6 autotune that skips the relay never flags.

Earlier claims, checked: "the autotune is refused (2 of 4 draws at cone 6, 3 of 4 at the default level)": **withdrawn** for the falling model (0 of 6 refused at cone 6, 2 of 6 at the default level; 4 of 6 results at the default level differ from the noise-off kind), and for constant noise 1 of 6 refused at the default level and 0 at cone 6 but 9 of 12 runs degrade to QUICK; "on a one-zone kiln a false guard 1 trip ends the autotune": **confirmed** for constant 8 C and above (3 of 3), not for the falling model; "0.1 to 0.5 cone on a cycling zone in a cone 6 firing": **confirmed in size for the one-zone kiln** (0.12 to 1.27 cone), **withdrawn for three zones** (0.0 to 0.14 cone); "no guard trips to 60 C steps": not re-run. Draws are few (6 for the falling model, 1 or 2 for constants): a seed-sized effect cannot be separated from a real one.

### 7.7 Should the lag compensation be softened while the detector is latched? (idea only, no code)
On the real log the compensation made the step 1.9 to 2.6 times larger at the PID, the guards and the lag display (median 12.6 C compensated against 6.7 C raw at 06:30Z; 10.3 against 4.1 at 07:30Z): the compensation turns a two-level offset into a spike plus a decay. With the detector latched the controller would see a smaller disturbance if the zone's `tc_sheath_tau_s` were used at about a third (20 s instead of 60 s), at the price of a slower correction of a real fast change. This was NOT simulated; the number above is from the real log only. Recommendation: do not build it before the thermocouple is fixed on the kiln; the compensation stays honest for the healthy zones.

## 6. Files and reproduction

Section 7 files: `data/tcnoise/raw_cols.csv` (raw readings and relay commands of the three zones, built by the snippet in the commit that added it: `actual_c - tc_lag_corr_cc/100` and `relay_on` from `poll.jsonl exec.zones`), `run_level_rows.sh` (the re-run matrix), `firmware/KilnFW/App/test/test_tc_noise_real_extract.h`.

`docs/sim/data/tcnoise/`: `readings_cols.csv` (real log columns used), `real_analysis.txt`, `filters_real.txt`, `at_rows.txt` `at_rows_amp.txt` `at_rows_seeds.txt` (autotune), `results/` (firing matrices, detector replay), `hold_stats_*.md`, `prototype_hooks.patch` (the committed default-off sim switches: `KILN_TCNOISE` in `sim_plant.c/.h`, `RX_TCNTRACE` and `RX_TCNFILT` in `sim_realexec.c`), `recommended/` (C core, tests, `recommended_change.patch.txt`), runners `run_rows.sh` `run_at.sh` `run_at_seeds.sh` `fire_matrix.py`. Scripts: `docs/sim/tcnoise_extract.py` (copy the columns), `tcnoise_real.py`, `tcnoise_detector.py`, `tcnoise_detector_sim.py`, `tcnoise_filters.py`, `tcnoise_trace_stats.py`, `tcnoise_at_table.py`. Build: `build_host_tests.ps1 -OutDir <d> -Only 'sim_tube_study|sim_realexec'`. Rows: `bash run_rows.sh <d> <out>` (autotune and one-zone), `python fire_matrix.py <d> <rows dir> <out> [cycling|filter|kmax]`.

Not done or uncertain: the real relay test (not reached); the Pico was not simulated; no real-fault rows with the filter on; the model's first-sample peaks (+10 to +19 C) and the on-level shift are not reproduced; draws are few (4 noise seeds on one plant; the plants and the autotune differ by chance, so no row here is statistical); bottom/top disturbed together (the real kiln could develop it on the others) was not run; the as-run plant is unaffected only because its levels stay below 940 C; the detector's sample-clock timing was only replayed offline; at most 4 simulation processes ran at a time.
