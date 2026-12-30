# LOGTUNE2: would the settings worked out from the owner's kiln log fire well on the refitted plant?

Measurement study, 2026-12-26. Host simulation only. No kiln, board or kiln address was touched, nothing was entered, no shipped code changed. Plant `ownerkiln2` (variant 4, `docs/sim/OWNERKILN2_MODEL.md`, commit 26822c6f5), the settings of `docs/sim/LOGTUNE_STUDY.md` (cherry-picked from 11fa073bf as d98386d0a). Data and scripts: `docs/sim/data/logtune2/`.

## Answers in plain words

1. **Is L safe and good enough for a first cone 04 firing? For cone 6? Margin to the guards?**
   **Cone 04: yes, on every bracket.** 48 firings with witness off (nominal, low, high and as-run loss; clean and with the top thermocouple disturbance; 3 to 9 seeds per cell): worst cone error 0.08 clean (27 firings), 0.15 with the falling and 0.19 with the constant disturbance (18 firings; target 0.35), no trip, no fault, 10.9 to 11.5 h, highest reading 1061 C against a programmed 1056.8 C. With the witness segment set the end is made by heat work and moves the error by up to 0.14 cone (below). Zone spread in the climb 5 C on average, 14 C at most.
   **Cone 6: yes on a nominal kiln, with one condition.** Clean, 27 firings on nominal, low and high loss: worst error 0.15 cone, no trip. Duration is long: nominal 13.7 to 14.4 h, low-loss kiln 11.7 to 11.9 h, high-loss kiln 16.6 to 18.8 h, and the highest reading is only 1186 to 1191 C (nominal) or 1166 to 1168 C (high loss) because the kiln cannot reach the programmed 1212.8 C; the cone is made by heat work (question 4). The condition: with the disturbance that **stays at 5 C** on the top reading, 10 of 27 such cone 6 firings miss the target (low-loss kiln: 7 of 9 over-fire by +0.4 to +0.7 cone; high-loss kiln: 1 of 9 never finishes within 60 h and 2 of 9 stop short with +1.7 to +2.2). With the disturbance falling from 8 to 1.5 C (as measured) all 27 noisy cone 6 firings on nominal, low and high stay within 0.13 cone. Nothing tripped.
   **Margins (simulated):** guard 4 lag behind the target at most 29 C (cone 04), 34 C (cone 6) against the 46 C band the harness counts (12 to 17 C left); guard 8 (150 C for 1800 s as the owner set it): readings never more than 11 C (cone 04) or 16 C (cone 6) apart, 134 C left, and the guard was proven live by a negative control (it trips at once with a 3 C setting); guard 3: no event in any L firing; guard 1: no at-rail window opened (one W firing opened one, no trip); highest reading 1206 C (low loss) against max_temp_c 1355 C, 149 C left.

2. **Is today's set B really dangerous or only poor?** **Only poor on this plant, with one real exception.** On nominal, low and high loss B fires cone 04 and cone 6 without a trip: cone 04 -0.21 / -0.07 / -0.14 (bottom / middle / top, nominal) in 10.1 to 10.3 h, the final hold 4.5 C hot and the 90 C candle hold 4.5 C hot (L: 0.1 C cold and 0.3 C hot); cone 6 -0.08 / +0.11 / -0.08 in 12.7 to 13.4 h, with 1 of 9 high-loss firings ending short at -0.65 (L: none clean). The exception: on the **as-run bracket** B false-trips guard 3 ("heat commanded off 3381 s but temperature rose 60 C", possible welded relay) at 0.9 to 1.1 h in 5 of 6 slow-start firings (cone 04 and cone 10; commanded off 2600 to 3400 s); L does not. The as-run bracket is the least trustworthy plant (OWNERKILN2_MODEL.md), so this is a warning, not a prediction. The old plant's guard 4 trips of B at cone 6 (LOGTUNE_STUDY.md) **do not appear on the refitted plant**. Cone 10 cannot be reached by any set (see below); with B and the 5 C disturbance one of three nominal cone 10 firings trips guard 4 at 25.6 h.

3. **What does a person lose by typing only the gains?** **Gains only (Kp, Ki, Kd, no model) cannot start a slow schedule.** Cone 04 and cone 10 (they begin with 60 C/h and a candle) fault with a guard 3 false weld alarm at 17 to 28 minutes in 60 of 60 firings (all brackets, clean and noisy): the middle zone sits 1 C above its setpoint, gets no duty for 20 minutes while its neighbours warm it, and the guard reads that as a welded relay (sim; it depends on the zone coupling, which the fit leaves on a bound). Cone 6 (150 C/h start) runs but takes 16 to 23 h instead of 14 h and misses more often (+0.48 clean on the low-loss kiln; +2.3 with the disturbance on the nominal one). **Typing K, tau and dead time with the gains (what the web page offers) recovers everything**: cone errors within 0.01 of L, hours +0.1 to +0.3, one of three high-loss cone 6 firings ends short at +1.5. The loss curve (not typeable) costs nothing measurable.

4. **Which schedule lets this kiln finish cone 6 best?** See the section below. Short: **keep the shipped medium schedule (150 C/h to 1112.8 C, then 60 C/h to 1212.8 C, 10 min).** The kiln cannot get there, so the final ramp simply keeps running and the executor ends heating when the heat work of the plan is delivered ("equal miss" rule, held back about 7 h on a nominal kiln): cone -0.03 / +0.11 / -0.03 at 14.0 h (13.7 to 14.4) nominal, 17.6 h (16.6 to 18.8) high loss, 11.7 h low loss; hottest reading 1186 to 1191 / 1166 to 1168 / 1206 C; nothing faults. A plan that asks only for what the kiln can do (60 C/h to 1165 C, hold 3.5 h) gives -0.12 / +0.10 / -0.12 nominal and -0.32 / -0.23 / -0.33 high loss at 15.7 h and 16.6 h: 1.7 h slower on a nominal kiln, 1 h faster on a high-loss kiln, and the hold really runs. Faster final ramps (100 to 150 C/h) end 0.3 to 0.45 cone short, raising the hold at 1212.8 C from 10 min to 1 h over-fires by +1.4 to +1.6 cone. **Above 954 C all of this is extrapolation.**

5. **What to watch in the first firing (three numbers).** Hottest of the three readings, in the shipped cone 6 schedule, L settings (simulated; the rates are over a +-30 C window):

   | | low loss | nominal / as-run | high loss |
   |---|---|---|---|
   | climb rate at 1050 C | 1.0 to 1.2 C/min | 0.80 to 0.96 | 0.64 to 0.78 |
   | climb rate at 1150 C | 0.66 to 0.79 | 0.20 to 0.38 | 0.04 to 0.12 |
   | time at which the reading passes 1150 C | 10.1 to 10.3 h | 11.4 to 11.7 h | 13.0 to 16.5 h |

   The climb rate at 1000 C does **not** tell the brackets apart (1.07 to 1.40 C/min, they overlap). At full duty the same numbers are 0.91 to 1.03 / 0.58 to 0.73 / 0.37 to 0.49 C/min at 1100 C (`results/q5_fullpower.md`). Rule of thumb: below 0.15 C/min at 1150 C the kiln is the high-loss bracket and cone 6 will take 17 h or more; 0.2 to 0.4 is nominal.

## Settings and plant (what was run)

Zone order: the sim has 0 bottom, 1 middle, 2 top; the log has 0 top, 1 middle, 2 bottom. The gains files in `data/logtune2/gains/` are in sim order (the logtune files already are).

| set | what | Kp bottom / middle / top | Ki | Kd | model |
|---|---|---|---|---|---|
| **L** | the log set of LOGTUNE_STUDY.md | 0.0189 / 0.0092 / 0.0188 | 5.5e-6 / 1.07e-6 / 4.6e-6 | 0 | K 1112 / 2725 / 1183, tau 11480 / 28810 / 13570 s, dead time 218 / 224 / 210 s, loss curve |
| **Ln** | L gains, no model, no loss curve (gains only) | same | same | 0 | none |
| **Lk** | L gains with K, tau, dead time only (what the web page can take) | same | same | 0 | K, tau, dead time, no loss curve |
| **B** | stored on the kiln today | 0.0371 all | 1e-4 all | 0.7476 all | none |
| **W** | cautious: the low end of every range of the LOGTUNE table | 0.0188 / 0.0090 / 0.0186 | 5.3e-6 / 0.99e-6 / 4.4e-6 | 0 | as L |

Harness: the real profile executor on the sim plant (`sim_realexec`, `ownerkiln2`, `RX_VARIANT=4`), heater window 60 s, minimum on 10 s, max ramp 300 C/h, max_temp_c 1355 C, thermocouple tube 60 s, lag compensation as shipped, current sensors on. **Guard 8 on** (`RX_XZONE_C=150`, 1800 s, the owner's setting of 2026-12-18; the stock harness has it off, a stub patch in `patch/logtune2_harness.patch` turns it on; the harness numbers it guard 9). The two-level top thermocouple disturbance `KILN_TCNOISE_LEVEL` was ported from the CPHOLD tree (d6fe9005d) into this tree's `sim_plant.c` by the same patch: "falling" = `2,8,1.5,7200,947,1` (8 C falling linearly to 1.5 C over 2 h, onset 947 C), "constant 5" = `2,5,5,0,947,1` (the return of 5 C). The CPHOLD tree's advisory detector is not in this tree.
Brackets of ownerkiln2: nominal (`nom`), low loss, high loss, as-run (3 zones) and nominal one zone. Profiles: the h10 cone 04 / 6 / 10 programs (60 C/h to 90 C and a 1 h candle, then 150 C/h, 60 C/h ... for cone 04; 150 C/h then 60 C/h for cone 6 and 10), all within the max ramp. Variations ("seeds"): base; seed 11, start 18 C, mains walk 1 %; seed 12, start 28 C, mains walk 1 %; for cone 04 / 6 on nominal, low and high further six (seeds 13 to 18, starts 17 to 28 C). Witness: `RX_WITNESS=1` sets up the witness segment (no cones are placed in this harness, so no cone observation is fed back). Of 135 witness-on / witness-off pairs, 116 are identical (all cone 6 and cone 10 pairs, L clean); the 19 that differ are cone 04 (B +0.1 cone and +3 min on every bracket, L with the disturbance up to 0.14 cone, one-zone L -0.12 cone): with the segment set the final hold ends by heat work. Witness feedback from placed cones is not simulated.

## Measured, simulated, extrapolated

| item | kind |
|---|---|
| the gains, models and loss curve of L | derived from the **measured** log of 2026-12-26 (LOGTUNE_STUDY.md) |
| every firing, cone error, duration, trip, margin in this document | **simulated** (plant fitted to the log up to 954 C) |
| plant behaviour above 954 C: reach near 1200 C, rates at 1050 to 1150 C, the high-loss and low-loss brackets, the whole cone 6 and cone 10 work | **extrapolated** (the log ends at 954 C; low and high differ from nominal only in the loss growth above 950 C, a width and not a probability) |
| the top thermocouple disturbance | **measured** on the kiln (TCNOISE study), reproduced by a two-level model in the sim |
| what the firmware does when a plan is unreachable | the real executor code run on the sim, so the rule is real and the plant is simulated |

## Main table (clean runs, witness off, worst case over the seeds of each cell)

Cone errors are signed, bottom / middle / top (negative = short); "hours" is the end of the run; "highest reading minus programmed peak" is negative when the kiln never reached the program; "outcome" counts firings; `results/runs.csv` has every one of the 783 runs with its trips (guard, time, text), spread, lag, probe counts and finished-short text. The harness prints no separate warnings; what it reports are trips, the finish reason and the lag counters, and those are what is listed.

| set | bracket | cone | runs | worst cone error bottom / mid / top | hours (end of run) | highest face temperature C | highest reading minus programmed peak / worst overshoot at the lower holds C | zone spread in climb mean / max C | outcome |
|---|---|---|---|---|---|---|---|---|---|
| L | nom | 04 | 9 | -0.07 / +0.03 / -0.01 | 11.1 to 11.3 | 1057 | -0.1 / +0.3 | 5.1 / 14 | all 9 done, no trip |
| L | nom | 6 | 9 | -0.07 / +0.12 / -0.07 | 13.7 to 14.4 | 1190 | -21.6 / +1.2 | 4.3 / 14 | all 9 done, no trip |
| L | nom | 10 | 3 | -2.50 / -2.28 / -2.53 | 22.1 to 33.0 | 1206 | -68.7 / +0.2 | 3.6 / 12 | 2 of 3 finished short |
| L | low | 04 | 9 | -0.08 / +0.02 / -0.00 | 10.9 to 11.1 | 1059 | +2.1 / +1.4 | 5.1 / 14 | all 9 done, no trip |
| L | low | 6 | 9 | -0.10 / +0.07 / -0.06 | 11.7 to 11.9 | 1206 | -6.5 / +0.6 | 4.6 / 14 | all 9 done, no trip |
| L | low | 10 | 3 | -0.08 / +0.12 / -0.07 | 18.6 to 18.8 | 1263 | -12.6 / +1.1 | 3.9 / 12 | all 3 done, no trip |
| L | high | 04 | 9 | -0.07 / +0.03 / -0.02 | 11.2 to 11.5 | 1055 | -2.0 / +0.3 | 5.1 / 14 | all 9 done, no trip |
| L | high | 6 | 9 | -0.04 / +0.15 / -0.08 | 16.6 to 18.8 | 1167 | -44.3 / -4.9 | 4.0 / 14 | all 9 done, no trip |
| L | high | 10 | 3 | -6.00 / -5.74 / -6.04 | 21.6 to 23.3 | 1166 | -109.1 / -0.1 | 3.8 / 12 | 1 unfinished at 60 h; 2 of 3 finished short |
| L | asrun | 04 | 3 | -0.06 / +0.03 / -0.01 | 10.9 to 11.0 | 1056 | -1.3 / +2.4 | 4.1 / 12 | all 3 done, no trip |
| L | asrun | 6 | 3 | -0.05 / +0.12 / -0.07 | 14.3 to 14.6 | 1183 | -29.1 / -1.3 | 3.6 / 12 | all 3 done, no trip |
| L | asrun | 10 | 3 | -3.09 / -2.87 / -3.14 | 21.7 to 38.6 | 1199 | -75.9 / +3.8 | 3.3 / 10 | 2 of 3 finished short |
| B | nom | 04 | 9 | -0.21 / -0.07 / -0.14 | 10.1 to 10.3 | 1061 | +4.5 / +4.5 | 5.2 / 10 | all 9 done, no trip |
| B | nom | 6 | 9 | -0.08 / +0.11 / -0.08 | 12.7 to 13.4 | 1190 | -21.7 / +1.9 | 4.3 / 10 | all 9 done, no trip |
| B | nom | 10 | 3 | -2.28 / -2.06 / -2.32 | 21.7 to 32.0 | 1208 | -67.0 / +5.1 | 3.7 / 10 | 2 of 3 finished short |
| B | low | 04 | 9 | -0.22 / -0.09 / -0.13 | 10.1 to 10.3 | 1061 | +4.6 / +4.0 | 5.1 / 10 | all 9 done, no trip |
| B | low | 6 | 9 | -0.13 / +0.05 / -0.09 | 11.0 to 11.2 | 1210 | -2.2 / +1.6 | 4.8 / 10 | all 9 done, no trip |
| B | low | 10 | 3 | -0.09 / +0.10 / -0.09 | 17.5 to 17.8 | 1263 | -12.6 / +5.1 | 4.0 / 10 | all 3 done, no trip |
| B | high | 04 | 9 | -0.20 / -0.05 / -0.13 | 10.2 to 10.4 | 1061 | +4.7 / +4.3 | 5.2 / 10 | all 9 done, no trip |
| B | high | 6 | 9 | -0.63 / -0.43 / -0.65 | 15.5 to 18.0 | 1168 | -44.2 / +2.3 | 4.1 / 10 | 1 of 9 finished short |
| B | high | 10 | 3 | -5.71 / -5.46 / -5.76 | 21.5 to 23.1 | 1166 | -108.5 / +5.1 | 3.9 / 10 | 1 unfinished at 60 h; 2 of 3 finished short |
| B | asrun | 04 | 3 | -0.17 / -0.04 / -0.12 | 10.1 to 10.1 | 1061 | +4.3 / +7.3 | 4.4 / 10 | 2 of 3 FAULT g3@1.1h |
| B | asrun | 6 | 3 | -0.06 / +0.12 / -0.08 | 13.2 to 13.6 | 1183 | -28.9 / +1.9 | 3.8 / 10 | all 3 done, no trip |
| B | asrun | 10 | 3 | - | - | - | - / - | - | 3 of 3 FAULT g3@0.9h g3@1.0h |

Cone 10 (1276 C programmed) cannot be fired: nominal firings end finished short after 22 to 33 h on a 1204 C reading, the high-loss kiln does not finish (60 h limit) or ends short; only the low-loss kiln reaches it. This is the plant's reach, not the settings.
Ln and Lk, nominal and high loss (the other brackets in `results/tables.md`):

| set | bracket | cone | runs | worst cone error bottom / mid / top | hours (end of run) | highest face temperature C | highest reading minus programmed peak / worst overshoot at the lower holds C | zone spread in climb mean / max C | outcome |
|---|---|---|---|---|---|---|---|---|---|
| Ln | nom | 04 | 3 | - | - | - | - / - | - | 3 of 3 FAULT g3@0.3h |
| Ln | nom | 6 | 3 | -0.14 / +0.06 / -0.13 | 17.2 to 20.1 | 1188 | -24.3 / -19.5 | 5.6 / 31 | all 3 done, no trip |
| Ln | nom | 10 | 3 | - | - | - | - / - | - | 3 of 3 FAULT g3@0.3h g3@0.5h |
| Ln | high | 04 | 3 | - | - | - | - / - | - | 3 of 3 FAULT g3@0.3h |
| Ln | high | 6 | 3 | -0.12 / +0.14 / -0.14 | 19.8 to 22.9 | 1166 | -46.0 / -19.6 | 5.3 / 31 | all 3 done, no trip |
| Ln | high | 10 | 3 | - | - | - | - / - | - | 3 of 3 FAULT g3@0.3h g3@0.5h |
| Lk | nom | 04 | 3 | -0.07 / +0.02 / -0.01 | 11.2 to 11.3 | 1055 | -2.4 / +0.1 | 5.1 / 15 | all 3 done, no trip |
| Lk | nom | 6 | 3 | -0.07 / +0.11 / -0.07 | 14.1 to 14.3 | 1186 | -25.9 / -2.3 | 4.2 / 14 | all 3 done, no trip |
| Lk | nom | 10 | 3 | -2.50 / -2.28 / -2.54 | 22.6 to 33.8 | 1206 | -69.5 / +0.4 | 3.6 / 14 | 2 of 3 finished short |
| Lk | high | 04 | 3 | -0.08 / +0.03 / -0.02 | 11.4 to 11.4 | 1052 | -4.4 / +0.1 | 5.1 / 15 | all 3 done, no trip |
| Lk | high | 6 | 3 | +1.28 / +1.46 / +1.24 | 17.8 to 22.6 | 1168 | -43.8 / -9.4 | 4.0 / 14 | 1 of 3 finished short |
| Lk | high | 10 | 3 | -6.11 / -5.85 / -6.15 | 21.6 to 23.5 | 1166 | -109.4 / +0.3 | 3.8 / 14 | 1 unfinished at 60 h; 2 of 3 finished short |

With the top thermocouple disturbance, L and B (nominal, low, high; witness off):

**top reading disturbance falling 8 C to 1.5 C over 2 h**

| set | bracket | cone | runs | worst cone error bottom / mid / top | hours (end of run) | highest face temperature C | highest reading minus programmed peak / worst overshoot at the lower holds C | zone spread in climb mean / max C | outcome |
|---|---|---|---|---|---|---|---|---|---|
| L | nom | 04 | 3 | -0.08 / +0.02 / -0.02 | 11.1 to 11.3 | 1056 | -1.2 / +4.7 | 5.1 / 14 | all 3 done, no trip |
| L | nom | 6 | 9 | -0.13 / +0.08 / -0.13 | 13.6 to 14.3 | 1190 | -22.0 / +0.2 | 4.3 / 14 | all 9 done, no trip |
| L | low | 04 | 3 | +0.07 / +0.15 / +0.13 | 11.0 to 11.2 | 1060 | +2.7 / +4.7 | 5.0 / 14 | all 3 done, no trip |
| L | low | 6 | 9 | -0.13 / +0.03 / -0.09 | 11.7 to 11.9 | 1206 | -6.7 / +0.0 | 4.6 / 14 | all 9 done, no trip |
| L | high | 04 | 3 | -0.08 / +0.02 / -0.03 | 11.2 to 11.4 | 1053 | -3.5 / +4.6 | 5.1 / 14 | all 3 done, no trip |
| L | high | 6 | 9 | -0.11 / +0.11 / -0.13 | 16.5 to 18.6 | 1167 | -44.4 / -3.4 | 4.1 / 14 | all 9 done, no trip |
| B | nom | 04 | 3 | -0.21 / -0.07 / -0.15 | 10.1 to 10.2 | 1061 | +4.4 / +6.3 | 5.2 / 10 | all 3 done, no trip |
| B | nom | 6 | 9 | -0.14 / +0.07 / -0.14 | 12.7 to 13.3 | 1190 | -22.2 / +1.1 | 4.3 / 10 | all 9 done, no trip |
| B | low | 04 | 3 | -0.22 / -0.09 / -0.15 | 10.1 to 10.2 | 1061 | +4.4 / +6.2 | 5.1 / 10 | all 3 done, no trip |
| B | low | 6 | 9 | -0.17 / +0.16 / -0.13 | 11.0 to 11.3 | 1209 | -2.7 / +1.1 | 4.7 / 10 | all 9 done, no trip |
| B | high | 04 | 3 | -0.19 / -0.04 / -0.13 | 10.2 to 10.3 | 1060 | +3.9 / +6.0 | 5.2 / 10 | all 3 done, no trip |
| B | high | 6 | 9 | -0.75 / +0.83 / -0.77 | 15.2 to 20.9 | 1167 | -44.4 / +1.1 | 4.1 / 10 | 2 of 9 finished short |

**top reading disturbance constant 5 C (the return)**

| set | bracket | cone | runs | worst cone error bottom / mid / top | hours (end of run) | highest face temperature C | highest reading minus programmed peak / worst overshoot at the lower holds C | zone spread in climb mean / max C | outcome |
|---|---|---|---|---|---|---|---|---|---|
| L | nom | 04 | 3 | -0.08 / +0.02 / -0.02 | 11.1 to 11.3 | 1055 | +0.3 / +2.6 | 5.1 / 14 | all 3 done, no trip |
| L | nom | 6 | 9 | -0.14 / +0.05 / -0.14 | 13.6 to 14.3 | 1190 | -22.0 / +0.3 | 4.3 / 14 | all 9 done, no trip |
| L | low | 04 | 3 | +0.11 / +0.19 / +0.17 | 11.1 to 11.2 | 1060 | +4.4 / +2.7 | 5.1 / 14 | all 3 done, no trip |
| L | low | 6 | 9 | +0.54 / +0.70 / +0.58 | 11.7 to 12.3 | 1209 | -3.2 / +1.6 | 4.6 / 14 | all 9 done, no trip |
| L | high | 04 | 3 | -0.08 / +0.03 / -0.03 | 11.2 to 11.4 | 1053 | -3.4 / +2.6 | 5.1 / 14 | all 3 done, no trip |
| L | high | 6 | 9 | +2.03 / +2.21 / +1.99 | 16.5 to 27.9 | 1170 | -41.6 / -3.7 | 4.0 / 14 | 1 unfinished at 60 h; 2 of 9 finished short |
| B | nom | 04 | 3 | -0.19 / -0.05 / -0.15 | 10.2 to 10.3 | 1060 | +4.0 / +4.6 | 5.2 / 10 | all 3 done, no trip |
| B | nom | 6 | 9 | -0.15 / +0.05 / -0.15 | 12.7 to 13.3 | 1189 | -22.4 / +1.9 | 4.4 / 10 | all 9 done, no trip |
| B | low | 04 | 3 | -0.17 / -0.05 / -0.15 | 10.1 to 10.2 | 1060 | +4.6 / +4.6 | 5.1 / 10 | all 3 done, no trip |
| B | low | 6 | 9 | -0.19 / +0.28 / -0.15 | 11.1 to 11.4 | 1209 | -2.6 / +1.0 | 4.8 / 10 | all 9 done, no trip |
| B | high | 04 | 3 | -0.11 / +0.03 / -0.07 | 10.2 to 10.3 | 1060 | +3.9 / +4.2 | 5.2 / 10 | all 3 done, no trip |
| B | high | 6 | 9 | -0.66 / -0.47 / -0.69 | 15.3 to 17.7 | 1167 | -44.6 / +1.2 | 4.1 / 10 | 1 of 9 finished short |

One zone, nominal (the kiln as one zone with the middle thermocouple). The log settings are for three zones; here the middle zone's gains were used for the one zone (L, Ln, B) and, as a derived what-if, Kp and Ki three times and K a third (`Lz3`). The cone error is that of the true bottom / middle / top section. Cone 6 finishes short in every one-zone firing (plateau rule), worst of three seeds -0.8 to -0.9 for L, B and Lz3; this is the one-zone rule, not a gain effect.

| set | bracket | cone | runs | worst cone error bottom / mid / top | hours (end of run) | highest face temperature C | highest reading minus programmed peak / worst overshoot at the lower holds C | zone spread in climb mean / max C | outcome |
|---|---|---|---|---|---|---|---|---|---|
| L | nom | 04 | 3 | -0.77 / -0.62 / -0.70 | 11.2 to 11.5 | 1043 | -13.5 / -4.0 | - | all 3 done, no trip |
| L | nom | 6 | 3 | -0.87 / -0.68 / -0.87 | 12.5 to 12.9 | 1185 | -27.2 / -24.1 | - | 3 of 3 finished short |
| L | nom | 10 | 3 | -6.32 / -6.07 / -6.32 | 17.2 to 19.0 | 1197 | -77.8 / -4.0 | - | 3 of 3 finished short |
| Ln | nom | 04 | 3 | -0.47 / -0.31 / -0.39 | 19.0 to 19.8 | 1033 | -23.5 / -5.5 | - | all 3 done, no trip |
| Ln | nom | 6 | 3 | -5.39 / -5.15 / -5.33 | 14.5 to 14.5 | 1122 | -90.1 / -24.4 | - | 2 of 3 FAULT g1@15.3h g1@15.9h; 1 of 3 finished short |
| Ln | nom | 10 | 3 | -6.19 / -5.93 / -6.18 | 24.3 to 36.8 | 1151 | -124.3 / -4.5 | - | 1 unfinished at 60 h; 2 of 3 finished short |
| B | nom | 04 | 3 | -0.31 / -0.15 / -0.23 | 9.9 to 10.1 | 1060 | +3.0 / +3.5 | - | all 3 done, no trip |
| B | nom | 6 | 3 | -0.93 / -0.74 / -0.92 | 12.3 to 12.5 | 1182 | -29.3 / -3.4 | - | 3 of 3 finished short |
| B | nom | 10 | 3 | -7.78 / -7.52 / -7.77 | 16.0 to 17.7 | 1195 | -80.1 / +3.7 | - | 3 of 3 finished short |
| Lz3 | nom | 04 | 3 | -0.29 / -0.13 / -0.21 | 10.0 to 10.1 | 1060 | +3.5 / +6.3 | - | all 3 done, no trip |
| Lz3 | nom | 6 | 3 | -0.83 / -0.65 / -0.83 | 12.3 to 12.7 | 1184 | -27.3 / -3.3 | - | 3 of 3 finished short |
| Lz3 | nom | 10 | 3 | -7.38 / -7.12 / -7.37 | 16.5 to 17.9 | 1196 | -78.9 / +8.9 | - | 3 of 3 finished short |

## Question 4 in detail: which schedule finishes cone 6

Plan = 150 C/h to a knee (1000 or 1100 C), then a final ramp (60, 100 or 150 C/h) to a peak P with hold H; L settings; 72 plans per bracket (variation 0) and the likely ones on three variations; `results/q4_pivot.md`, `results/q4_schedules.csv`. The cone error is the absolute cone-chart score at 60 C/h (`planf 0`); the shipped h10 profile scores -0.03 / +0.11 / -0.03 here against -0.06 / +0.12 / -0.07 with its own plan factor (a 0.03 difference of the scorer).
**What the shipped firmware does by itself.** The executor ends a firing when the heat work forecast of the plan is delivered, not when the peak is reached: if a zone cannot follow, the final segment keeps running at full duty and the "equal miss" rule (reason 1) ends heating when all zones have delivered the plan's heat work; if the forecast is above the plan the lead cap ends it (reason 2). So the schedule's peak and hold decide the cone number, the kiln only decides the time. Nothing faulted and no guard tripped in any of the 508 planned firings (364 grid firings, 144 reachable-plan firings, 24 more with 3 and 3.5 h holds); the only non-finishing cases are plans that ask for a long hold above the reach (P 1250 C with 3 h hold nominal, with 1 h hold on high loss), which run to the study's 60 h limit (hold-back cap, reason 3); the firmware has no time cap of its own in this harness.

Extract (final ramp 60 C/h, knee 1100 C, variation 0; cone error bottom / mid / top, hours):

| peak C, hold | nominal | high loss | low loss |
|---|---|---|---|
| 1190, 600 s | -0.65 / -0.57 / -0.65, 12.7 h | -0.55 / -0.47 / -0.56, 15.1 h | -0.69 / -0.62 / -0.67, 11.2 h |
| 1190, 3600 s | -0.04 / +0.08 / -0.04, 14.0 h | -0.03 / +0.12 / -0.04, 17.8 h | -0.05 / +0.04 / -0.03, 12.0 h |
| **1212.8, 600 s (shipped)** | -0.03 / +0.11 / -0.03, 14.0 h | -0.02 / +0.14 / -0.03, 17.9 h | -0.04 / +0.07 / -0.03, 11.7 h |
| 1212.8, 3600 s | +1.42 / +1.59 / +1.40, 15.9 h | +1.42 / +1.61 / +1.39, 24.8 h | +1.40 / +1.54 / +1.43, 12.7 h |
| 1250, 600 s | +2.59 / +2.76 / +2.56, 18.5 h | +2.79 / +2.98 / +2.75, 39.0 h | +2.39 / +2.55 / +2.41, 12.9 h |

Final ramp 150 C/h, same peaks and holds: 1212.8 C / 600 s gives -0.45 / -0.37 / -0.45 nominal and -0.44 / -0.36 / -0.45 high loss (0.4 cone short, 1 to 2 h less); 1190 C / 3600 s gives -0.18 / -0.10 / -0.18 nominal. The knee (1000 or 1100 C) changes nothing (hours +-0.1).

Plans the kiln can really hold (final ramp 60 C/h, P at or below the reach; `results/q4b_reachable_plans.md`, 3 variations): the highest reading follows P within 8 C and the hold runs for real.

| P, hold | nominal | high loss |
|---|---|---|
| 1150 C, 6 h | -0.12 / -0.05 / -0.12, 17.4 to 17.8 h | -0.31 / -0.23 / -0.32, 17.9 to 18.1 h |
| 1165 C, 3.5 h | -0.12 / +0.10 / -0.12, 15.6 to 15.7 h | -0.32 / -0.23 / -0.33, 16.3 to 16.9 h |
| 1165 C, 4 h | +0.14 / +0.29 / +0.13, 16.1 to 16.2 h | -0.23 / -0.15 / -0.24, 16.8 to 17.4 h |
| 1165 C, 6 h | +0.75 / +0.90 / +0.75, 18.1 h | +0.30 / +0.49 / +0.27, 18.8 to 19.4 h |

Holds of 2 h at 1165 C end 0.4 to 0.6 cone short on both (`q4b_reachable_plans.md`); 3 h gives -0.22 / -0.15 / -0.22 nominal and -0.41 / -0.32 / -0.42 high (`q4c_reachable_plans.md`).

**Reading.** On both brackets the shipped schedule reaches cone 6 within 0.15; it costs 14.0 h on a nominal kiln and about 18 h on a high-loss kiln, all of it spent in the final ramp being held back. A reachable plan (1165 C, 3.5 h) is 1.7 h slower on a nominal kiln and 1 h faster on a high-loss one, and its hold is a real hold at a temperature the kiln can keep, but it needs the owner to know the reach first, and 1165 C is at the high-loss ceiling (full power reaches 1160 to 1171 C at 40 h) so there the hold is a plateau at the limit and the cone result depends on how close the kiln gets (high loss, 3.5 h: -0.32 to -0.33). For the first cone 6 firing the shipped schedule is the better choice; after the first firing shows which bracket the kiln is (question 5), a 60 C/h ramp to a peak 20 C under the observed ceiling with a hold of 3.5 to 4 h is the alternative. A slower final ramp than 60 C/h was not run.

## Limits and what is not done

- The refitted plant is fitted to 954 C; reach, rates and bracket spread above that are extrapolated; brackets are widths, not probabilities. The as-run bracket fits the log worse and is shown for completeness.
- Cold response of the sim plant: LOGTUNE_STUDY.md found it faster than the real kiln's; the guard 3 false trips of Ln and of B on as-run are start-up effects and depend on the zone coupling (`hx`, on a fit bound). They are findings of the sim, not proven on the kiln.
- Seeds: 3 variations per cell; 9 for cone 04 / 6 on nominal, low and high (clean and, for cone 6, with the disturbance); the as-run bracket, cone 10, the one-zone rows and cone 04 with the disturbance have 3. Seeds change the reading noise, the start temperature (16 to 28 C) and a 1 % mains walk only; no equipment variation (a weak element, an unequal zone).
- Guard margins are from the harness's own counters (lag behind target, reading spread, probe starts); guard 3's margin was not measured (a crude commanded-off counter is in the CSV and is not trustworthy); guard 1 never opened a window, so its margin is untested here.
- Witness: only the witness segment set-up is simulated (it changes how a cone 04 hold ends); the trim from a real placed cone is not.
- One zone: gains for one zone were not derived from the log; the middle zone's were reused and a 3x scaled what-if added.
- Slower final ramps than 60 C/h, a candle for cone 6, and schedules on the low and as-run brackets beyond the grid were not run. The cone 10 rows say only that nothing reaches it.
- The scratch executable was built from the patched tree (`patch/logtune2_harness.patch`, a test-code patch of `sim_plant.c` and one stub in `test_profile_executor_prestart.c`); the patch is not applied in the repository.

## Citations and byte checks

- Plant and harness: commit 26822c6f5 (`docs/sim/OWNERKILN2_MODEL.md`, `sim_realexec.c`, `sim_plant.c`). Settings: commit 11fa073bf of the LOGTUNE worktree, cherry-picked here as d98386d0a (`docs/sim/LOGTUNE_STUDY.md`, `docs/sim/data/logtune/gains/*.txt`). Disturbance model: `sim_plant.c` of commit d6fe9005d (CPHOLD tree), lines 677 to 726 there.
- `data/logtune2/sources.sha256` has the SHA-256 of every source this study read (as `git:<rev>:<path>` blobs, line ends normalised) and of the produced gains, patch and result files. `python docs/sim/data/logtune2/scripts/verify_sources.py` (from the repository root) checks those hashes, that the gains files carry the numbers printed in LOGTUNE_STUDY.md and in the task (Kp, K, tau, dead time; B = 0.0371 / 0.0001 / 0.7476 without model), and that the logtune data is byte-identical to 11fa073bf. It was negative-tested with `tools/negtest.ps1` (see `data/logtune2/README.txt`).
- Guard numbers: THERMAL_GUARD constants in `thermal_guard.c` (guard 3: 1.0 C/min rate, 20 C margin, 120 s settle); guard 4 band 46 C is the harness's own counter (`sim_realexec.c` line 777).
