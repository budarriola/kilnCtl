# ONEZONE-G1B: guard 1 on a large one-zone kiln, the 90 rows and the hot starts (host-simulated, not kiln-verified)

(`ONEZONE_G1_STUDY.md` is the older study of the plateau end and the heater-edge steps; this one is its follow-up. Base: origin/dev a6e0c2142. Data: `docs/sim/data/onezg1/`.)

## Answer

- **ONEZONE-LARGE-G1 is closed.** The 90 rows of G4SEED section 7.4 (`large_1z`, preset gains, no model, cones 04, 6, 10, 10 noise seeds, each profile three times under the names 14/114/314 etc., which are the same firing) now give **0 guard 1 faults, 0 unfinished** (51 of 90 before G1FRAME). The 30 distinct firings end at -0.20 to -0.03 (cone 04, 13.3 to 14.1 h), +0.03 to +0.06 (cone 6, 20.8 to 21.2 h) and -6.61 to -6.45 (cone 10, 21.6 to 22.1 h: the kiln at its power limit finishes short, no fault). `base90.csv`.
- **G1-HOTSTART-1Z is NOT closed, and no rule was built.** The harness is not at fault (section 6): hot starts with a realistic structure state still fault. The cause is the PID after a hot start (section 6); the credit rules below do not cure it. Shipped code is unchanged; the harness got a structure offset switch and a pin (section 6).

## 1. Hot starts on the base (`large_1z`, cone 6, seed 1, 6 gain sets x element power 1.0 / 0.85 x with / without a current sensor = 96 rows, `base_hot96.csv`)

The current sensor changes nothing (all 48 pairs give the same second, cone and trip): the preset plant's zone has no peer, so guard 1's current relief never applies.

| start | power 1.0 | power 0.85 | trip seconds (range) |
|---|---|---|---|
| 600 C | 0 / 6 faults, +0.02 to +0.12 | 0 / 6, -10.9 to -12.0 (finished short) | - |
| 800 C | 0 / 6, +0.07 to +0.10 | **4 / 6** | 1193 to 1300 |
| 1000 C | **3 / 6** (1247, 34271, 1252) | **6 / 6** | 761 to 34271 |
| 1100 C | **6 / 6** | **6 / 6** | 798 to 2612 |

Total 50 of 96 rows fault (25 of 48 without the current-sensor duplicates). Cone error at the trip -37 (800 C) / -17 (1000 C) / -9 (1100 C).

## 2. Cause

Trace of every faulting row (`one.sh`, `tr.py`; reading, duty, setpoint every 10 s):
1. **The sag.** At the start the heat is off for 3 to 4 minutes (ramp lock, PID), the reading falls 15 to 30 C (1000 C start: 1000 to 979.7 C at 320 s) and then climbs back at 2 to 3 C/min with the element at full duty (to 997 C at 640 s). Guard 1's window closes on the reading it started on: rise 0.1 to 2 C against 5 C (or the 1.5 C floor), while the zone rose 18 C from its low point. The PAUSEFALL credit (rise from the lowest 60 s mean) exists only in the first window after a start or resume (`g1_settle_s`, 300 s, zeroed at the first slide); these trips come in the second window (647 to 1247 s, 604 to 1204 s, 761 s).
2. **The flat kiln.** From a 1000 C or 1100 C start the reading climbs back to 1091 to 1100 C and then stays flat (+0.00 to +0.5 C per 10 min, duty 1.0, 14 A present, the plan 20 to 30 C higher) for 20 to 50 minutes (`t_d`: 1091.0 to 1091.4 C from 1800 to 2612 s). That is a kiln at its power limit in the plant's hot-start state; the owner rule for it is "finishes short", which the plateau end does (needs 600 C, heating proven, and a full 45 minute shape history, KNOWN_ISSUES M7). The guard 1 trip comes at 33 to 51 minutes, before that history exists. The late rows (`k01t900` 1.0 from 1000 C, 34271 s, 1151 C, rose 1.41 of 1.5; `def` 1.0, 18647 s, rose 1.55 of 5.0 at 0.05 C/min) are the same flat kiln near 1090 to 1150 C (PLATEAU-KNIFE family).

## 3. What was tried

| candidate | hot rows (96, all faulting ones) | real faults | verdict |
|---|---|---|---|
| **A**: the PAUSEFALL credit (rise from the window's lowest 60 s mean) in EVERY window: one line in `g1_rise_tick` (drop the `g1_settle_s > 0` clause) | 50 -> 42 faults; all 8 faults at 800 C cured; every 1000/1100 C row only DELAYED (rose 0.0 to 0.5 C): 761 -> 1361 s, 1247 -> 1847 / 18647 s, 1244 -> 2444 s, 798 -> 1998 s (`hot_v1.csv`) | 240 rows unchanged except the 26 hot rows whose base trip WAS the false trip (all later by exactly 600 s, never a cold-start or 600 / 800 C row); no cone above +0.35 (`fault_v1.csv`, `cmpf.py`) | **rejected**: 13 assertions of the guard 1 unit tests fail with it (slipped thermocouple that recovers 60 %, uneven heater-edge steps on a real stall, cool G1, PAUSEFALL variants 4, 5, 6, 10): an edge step or a slip looks like a rise from the low |
| **B**: the same credit but only for the first 1500 s after a start or resume (`THERMAL_GUARD_G1_SETTLE_S` 300 -> 1500, `g1_settle_s` kept across the first slide; 2 lines; `onezg1_settle1500_unlanded.patch.txt`, never committed to code) | the 800 C rows (the sag is in the first 25 minutes) and the delay of A | the edge-step and slip unit tests pass | **rejected**: PAUSEFALL variants 4, 5 and 10 fail by design (a fall that begins after the first 300 s is judged as a dead element; the same shape as the hot-start sag); loosening them needs the owner and still leaves cause 2 |
| the floor rule ("known full-power rate", "the rise in the first minutes") | not built | - | the hot-start plant gives no rate to learn from: the first minutes are a fall, and at the flat kiln the rate is 0.0 to 0.5 C/min, indistinguishable from a dead element reading flat in 10 minutes without the current (frozen reading too) |

Real-fault matrix (`og_fault.py`, 240 rows on base and on A): `large_1z` and `ok3_1z` (gains `Ln_oz`, with the current sensor), dead, weak 0.5, detached, frozen, weld, pulled, from a cold start (injected at true 600 and 1000 C) and from 600, 800, 1000, 1100 C (injected 700 s and 1500 s after the start), with and without the current sensor. Base detections (cold start): dead 20 + 18 guard 1, 2 guard 4; frozen guard 1 / guard 8 12 + 8 and 10 + 6, 4 not found (`ok3_1z`, as on base); weld 12 of 20 not found on `large_1z`. A changes none of them (same guard, same second); only the 26 hot t1500 rows move, because their base trip was the healthy kiln's false trip at 1244 / 1247 s, before the fault.

Healthy rows with A: the 30 distinct firings above are identical to base (end second, cone, no fault); the sim_realexec self-check passes (0 failed).

## 4. What would be needed

A verdict for "flat, live, full duty, current present, reading at least 600 C" that does not wait 45 minutes and does not excuse a frozen reading: the spread (max minus min) of a window's 60 s means or of its raw readings is zero for a frozen reading and 0.1 C or more for a live one (noise 0.3 C in the sim; not measured on the device). It also needs cause 1 (a credit that knows an edge step from a sag, and only at a start). Both belong with the PLATEAU-KNIFE and M7 work, not in a 40 line change. ROADMAP G1-HOTSTART-1Z carries this.

## 6. Is the hot start realistic? (follow-up)
- **No node is left cold.** `RX_START_C` sets element, sensor node, soak mass L, tube, delay ring and lag chain (and the ownerkiln nodes); trace at a 1100 C start: E 1099.6, L 1099.98, S 1100.0. New switch `RX_START_L_OFF=<C>` (structure above/below the chamber), `rx_set_start`, self-check pin `start nodes`.
- **Real pause, resume works.** Pause at 1000 C for 600 s and 3600 s on `large_1z` (gains def): finished, +0.07 and +0.03, no trip. After a 20 min stop the structure is 16 to 20 C above the chamber (L 941, chamber 925).
- **Structure offsets, `large_1z` faults (of 12 rows per cell, 0.85 and 1.0; +/-20 C: 6 rows, power 1.0):** 0 C: 600/800/1000/1100 = 0/4/9/12; +20: 0/1/2/6; -20: 0/3/5/6; +50: 10 (guard 3)/3/7/12; +150: all guard 3 at 121 s; -50 and -150: nearly all guard 1 at 630 to 790 s. `ok3n_1z` 1.0: +0 faults only at 1100 (1421 s), +50 only 1100, -50 none, +150 guard 3 at 121 s, -150 guard 1 at 630 s. `nom_3z` 1.0: +0 none, -50 none, +50 and +150 guard 3 at 121 s (heat off 120 s, reading rises 30 C: the hot structure re-warms the chamber, read as a welded relay), -150 guard 1. So a realistic restart (structure 16 to 20 C hotter) still leaves `large_1z` faulting from 1000 and 1100 C, and a structure 50 C hotter gives a guard 3 false trip on every plant: a second hot-start bug (see ROADMAP).
- **Why the heat is off for 190 s.** The setpoint does start at the reading (1000.4 C), so the sag is not a setpoint step. The PID has no integral and no feed-forward after a start (no model), so its duty is Kp x error: it needs 15 C of error (duty 0.6) to hold the 1000 C loss; the kiln cools 4 C per minute until then. A bumpless start (hold duty from the loss at the start temperature) is a controller change, not a guard change, and not small.

## 7. Not checked
The kiln itself; hot starts with a stored model; three-zone hot starts; guard 4's late fault after A (1100 C `k01t900` 0.85: guard 4 drift at 1370 s instead of guard 1 at 1296 s); the 36 power rows (100 / 90 / 80 / 70 %) for A (stopped when A was rejected; the 30 firings above were compared).
