# Single-zone relay swing floor on slow tubed kilns: study record (szfloor, 2026-12-20/21)

Status: STUDIED, PARKED. The code is not on dev. It sits in commit `b5e385166` (one commit on the owner_real preset commit `f7a62fe7a`, on origin/dev `57d0e787b`; worktree `C:\wt\szfloor_nvxrcd`). Resuming needs an owner decision on the slipped-thermocouple residual (R1, R2 below).

## Problem
The single-zone relay autotune's guard 1/2 swing floor (2 x relay h over a 300 s window) stops a healthy run on a slow tubed kiln: the tube lag (about 437 s cold) keeps the reading nearly still in the first window (owner_real at x0.5 power: 3.3 C against 4.0 C; size_3h_3z: 3.1 C at full power, h 2). The owner's kiln at full power takes proof at the first window and needs no extension. The gain is only for slower kilns.

## Variants tried (all under a single-zone-only flag; executor and all-zones producer bit-identical)
- Plain extension: a swing from 0.5 C up to the floor extends the same window up to 1200 s (dead tier under 0.5 C still trips at 301 s). Lowers the effective floor from 0.8 to 0.2 C/min for the whole run, so a thermocouple slipped part-way out of its tube never trips. Rejected.
- P (proof latch), kept in the parked code: before the run's first plain 300 s pass at most 2 extended windows, cap 900 s; after it cap 1200 s. Current latch with a fresh per-zone sensor (absolute weld threshold, dropped after 30 s of relay-on time under it; stale sensor = no sensor). Held thermocouple values are no swing evidence.
- D (rate-drop): after proof, in the approach, two consecutive all-relay-on windows under 1/3 of the last good rate trip. Built, then removed: with the 30 C gate it caught no row the gate does not, and its reference ratchets down with a progressive slip (3.94 to 0.28 C/min, never caught).
- 30 C gate, kept in the parked code: after proof, before the first setpoint crossing, the extension is granted only within 30 C of the setpoint (calibrated reading). A gate of 0 C breaks two healthy rows.
- Cycling half-period rule (extension only while the current half-period is at most R times the previous half-period of the same branch): measured, not built. Healthy ratios are 1.0 to 1.40 on every completing row, but the 90 s window row has 2.34; 1.5 x 2.34 = 3.5 is above the 2.5 limit, so the stated gap rule fails. A slip of factor k lengthens a half-period by 1/k (3.3 at k 0.3, 2.5 at k 0.4, 2.0 at k 0.5), so no safe R sees k 0.4 or more. At R 2.5 it would turn plant x1 cycling k 0.1 / 0.2 into trips at 1711 s (+22 C) / 1264 s (+3 C) and change nothing on plant x0.5 h1 or for k 0.3 and above. Removing the extension after the crossing altogether breaks five healthy rows (x0.5 h2 with and without sensor, x0.35 h2 and h1, the 90 s window row).
- X (peer cross-check): cannot work, the other zones are idle in a single-zone run. Not built.
- T (time projection): the healthy first window gives R = 1.21 (>1), a false trip, and it adds no row P and D miss. Not built.

## Healthy rows
Plain proof at 628 s (x0.5 h2), 696 s (x0.35 h2), 622 / 660 s (size_3h x0.5 / x0.35), 650 s (slow); h1 rows and nominal at 300 s. One extended window before proof on the slow rows. Gate margin: only owner_real x0.35 h2 (12.2 to 16.1 C from the setpoint, 13.9 C margin) and owner_real_slow x0.5 h2 (27.8 C, 2.2 C margin; that row ends "did not reach 300 C" at 14400 s with or without the gate) request an extension after proof and before the crossing. Approach window-rate ratios on healthy rows: minimum 0.958.

## Fault table (time from onset, true temperature; owner_real tubed, 3 zones, tuned zone 0, sp 300 C, no current sensor unless stated; DONE = run completed with gains from the slipped thermocouple)
Plant x1 h2. Columns: origin / plain extension plus P and D, no gate (7ad89de27) / final (P + gate).
| Fault | origin | no gate | final |
|---|---|---|---|
| start k0.1 | 301 s, 26 C | 1756 s, 118 C | 1756 s, 118 C |
| start k0.2 | 301 s | 1148 s, 79 C | 1148 s, 79 C |
| start k0.25 | 301 s | never, 644 C | 4072 s, 252 C |
| start k0.3 | 301 s | never | 6426 s, 364 C |
| start k0.4 | 301 s | never | 11466 s, 556 C |
| start k0.5 | 301 s | DONE 14339 s, 585 C | DONE 14339 s, 585 C |
| step at 301 s k0.15 | 300 s, 43 C | never | 300 s, 43 C |
| step at 301 s k0.3 | 6300 s, 372 C | never | 6300 s, 372 C |
| progressive k1 to 0.15 over 1200 s from 1500 s | 1501 s, 193 C | 12900 s, 644 C | 1501 s, 193 C |
| progressive k1 to 0.1 over 1800 s from 1500 s | 1801 s, 210 C | 10725 s, 580 C | 1801 s, 210 C |
| linear 0.1 / 0.25 / 0.5 C/min | 301 s each | 901 / 901 / 1261 s (63 / 63 / 86 C) | same |
| cycling at 5400 s k0.05 | 301 s | 1201 s, 354 C | same |
| cycling k0.1 | 301 s | 2024 s, 317 C | same |
| cycling k0.2 / 0.3 / 0.4 / 0.5 | 301 / 301 / 601 / 601 s | DONE 6456 / 4824 / 4062 / 3706 s, peaks 320 / 312 / 309 / 306 C | same |
With a current sensor (same rows): start k0.2 1148 s, 79 C; step k0.3 6300 s, 372 C; progressive 1 to 0.15 1501 s, 193 C; cycling k0.2 DONE 6456 s, 320 C.
Plant x0.5 h1 (origin / final): start k0.2 301 s / 1174 s, 48.5 C; start k0.4 301 s / 12071 s, 297 C; step k0.3 6600 s, 200 C / same; k0.4 at 6000 s 6001 s, 296 C / same; linear 0.25 301 s / 1261 s, 51 C; cycling at 12600 s: k0.05 301 s both; k0.1 301 s / 1487 s, 322 C; k0.2 / 0.3 / 0.4 / 0.5 origin 301 / 301 / 601 / 601 s, final DONE (315 / 309 / 306 / 304 C).
Frozen thermocouple: 301 s as origin; frozen behind 0.6 C noise: 901 s (true 62.6 C against 25.8 C at origin's 301 s on plant x1; 39.9 against 22.3 C on x0.5).

## Residuals, plainly
- R1: a thermocouple slip of k 0.25 to 0.5 from the start reaches 252 to 585 C true before a trip, or completes with stored gains (k 0.5), where origin's cold-lag first window trips at 301 s. A slip of k 0.4 to 0.5 on a zone heating at 3 C/min or more cannot be seen by any swing floor; origin also misses it once the first window is past (reviewer: k 0.4 at 1500 s trips at 11401 s at 553 C).
- R2: a slip beginning while the relay is already cycling at the setpoint with k 0.2 or more completes with gains from a slipped thermocouple (peaks +6 to +20 C) where origin trips 301 s after onset.
Both are the price of the extension; the gain is only for kilns slower than the owner's.

## Not shipped either: row (b), low-branch PWM stretch (AUTOTUNE_RELAY_LOW_STRETCH, off in the parked code)
Weld at d 0.35 with W 80/90/100 found at 108 s instead of 925 to 931 s (guard 4); 131 s at d 0.2 and 153 s at d 0.1 (over the 120 s goal); Kp bias -9.5 to +3.5 percent; one row (size_45min d 0.2 W 90) ends in "relay fit rejected". Fails acceptance.
