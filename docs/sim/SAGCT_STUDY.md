# SAGCT: guards 1 and 4 wait out a mains sag seen in the zone's own current

Verdict: built (host-simulated, not kiln-verified). It removes most false faults of a mains sag. Accepted by the coordinator (2026-12-30):
a thermocouple that slips or is pulled DURING a real sag may be found later (up to the 25 minute wait and a guard window); one sag row ends at
+0.46 cone; some rows shift by 0.01 to 0.03 cone. A slip and a sag within the same 25 minutes is rare: a few such rows over +0.35 cone are
accepted, one above +1 cone that a small change avoids is not. Two of the 88 slip rows are left, worst +0.77 cone;
a slip after the return or in a hot start leaves five rows at +1.02 to +1.33 (see "A slip after the power is back").
All numbers under "Results" and "Slip during a sag" are from one run of the final code over all rows.

## Idea
Reference = the zone's own relay-on current earlier in THIS firing (1-minute buckets of settled on-seconds,
slow average that follows only readings at least 96 percent of itself, so it follows ageing and never a sag).
Sag = every heating zone with a sensor drops by the same share (4 percent or more, spread under 5 points,
none below 60 percent of its reference) at the same moment; a one-zone kiln: its own drop of 4 percent.
While it lasts (plus 10 min allowance for the climb back) a guard 1 or 4 trip is put off, at most 25 min in
total; then the guards judge as today. When the wait ends the guards get one fresh window. A trip is not put
off when the zone reads above its setpoint, in an autotune run, or when the reading is doubted (marked as slipped, unchanged
for 5 minutes, fallen further than this sag explains, or the safety thermocouple of a one-zone kiln testifies against it).
A trip that was put off stands when the wait ends and the reading is still further down than the lost heat explains.
A put-off zone that already did the heat work of its step ends finished short instead (existing mechanism).
Code: `profile_executor_sagct.h` (pure), `sagct_put_off` and `sagct_wait_over` in the executor, `exec_zone_reading_doubted` and
`exec_zone_fell_c` in relay_io, `thermal_guard_sag_restart` and `thermal_guard_sag_trip`; tests `test_sagct.c`, `test_sagct_glue`
(executor host test) and the `g4sag` rows of the sim_realexec self-check.

## Step 1: real current noise (docs/sim/data/sagct/real_noise.py, autotune_2026-12-25 readings)
On-current resolution 0.02 A; one reading sd 0.75 to 1.1 percent; 10-minute median steps: median 0.16 to
0.31 percent, p90 0.5 to 0.7, max 1.4 (2.9 once at 120 C heat-up). Current falls 5 percent between 60 and
227 C, then flat 13.29 to 13.44 A to 850 C. Fine for a 4 percent rule. The sim current did NOT follow the
mains before; now it does (current = sqrt of the power drop: 0.9 = -5.1, 0.8 = -10.6, 0.6 = -22.5 percent;
0 = no current).

## Results
sim_realexec, 1748 rows (docs/sim/data/sagct/final_rows.txt), each once with the rule switched off (base.csv) and once with the final code
(final.csv); the table is `tables.py base.csv final.csv`. "New over-fires": over +0.35 cone with the rule and not without it.

| rows | n | identical | faults without / with the rule | new faults | saved | over +0.35 cone without / with | new over-fires (worst) |
|---|---|---|---|---|---|---|---|
| current drop without a sag | 9 | 7 | 0 / 0 | 0 | 0 | 0 / 0 | 0 |
| current drop without a sag, real fault | 72 | 45 | 54 / 47 | 0 | 7 | 1 / 1 | 0 |
| elements partly dead | 49 | 30 | 35 / 26 | 0 | 9 | 0 / 0 | 0 |
| elements partly dead and sag | 18 | 18 | 18 / 18 | 0 | 0 | 0 / 0 | 0 |
| healthy, no sag | 73 | 73 | 1 / 1 | 0 | 0 | 0 / 0 | 0 |
| healthy, one sag | 525 | 328 | 253 / 94 | 0 | 159 | 0 / 1 | 1 (+0.46) |
| healthy, repeated sags | 72 | 24 | 49 / 38 | 0 | 11 | 0 / 0 | 0 |
| no current sensor, sag | 114 | 114 | 69 / 69 | 0 | 0 | 0 / 0 | 0 |
| other real fault alone | 310 | 310 | 177 / 177 | 0 | 0 | 48 / 48 | 0 |
| other real fault and sag | 186 | 129 | 150 / 115 | 0 | 35 | 17 / 21 | 4 (+5.33) |
| slip before, after or hot start, sag (T_) | 64 | 34 | 54 / 42 | 0 | 12 | 6 / 16 | 10 (+1.33) |
| slip during a sag (y_, V_) | 88 | 84 | 83 / 79 | 0 | 4 | 3 / 5 | 2 (+0.77) |
| thermocouple gap | 48 | 48 | 0 / 0 | 0 | 0 | 0 / 0 | 0 |
| thermocouple gap and sag | 48 | 35 | 9 / 4 | 0 | 5 | 0 / 0 | 0 |
| thermocouple lost for good and sag (l_, ld_) | 72 | 45 | 46 / 22 | 0 | 24 | 8 / 17 | 9 (+0.74) |

- No row faults with the rule that does not fault without it. The healthy rows that still fault (94 of 525) are mostly power out
  (0 percent), 60 percent power, 20 minutes and more.
- The one healthy over-fire is `g_ok3_1z_B_6_0_last100_0.8_20` (+0.46; without the rule a fault at -2.23).
- The same real fault with and without a sag (76 pairs): 19 found later, at most 925 s; one ends finished short instead (-0.18 cone).
  Against the same firing with the sag but without the rule the slow slides (0.5 C/min) are found up to 5 h later: there the sag's false fault had ended them.
- Real faults without a sag: identical, except elements partly dead (a fault up to 27 min later or finished short, never over).
- Thermocouple lost for good in the middle zone (l_, ld_): up to +0.74 cone, the same as without a sag.
- `O_nom_3z_m2_l100_sl1` (one zone of three with a sensor, slide of 1 C/min): +5.33 instead of +3.78, over both ways.
- A thermocouple gap of 60 to 300 s during a sag: 9 faults without the rule, 4 with it (one, `G_small_1z_A+300_g180_d400_0.8`, by the end-of-wait
  judgement: the reading was still 20 C down 10 minutes after the return, a kiln at its limit).

## Slip during a sag (88 rows: 7 plants, 9 to 40 C within 1 to 20 min, sag of 10 min to 80 or 60 percent power)
The guard trip that finds a slip was put off; when the wait was over the reading climbed again under full power and nothing showed the
offset. A put-off is therefore refused when the reading fell further, from its highest 5 minute mean of the last 45 minutes, than the sag explains.
A sag to the share s of the current takes 1 - s^2 of the heat. The limit (`sagct_fall_max_c`) is
(1 - s^2) * (45 C * exp(-t / 3 min) + 2 C/min * length of the sag), t = the time since the power came back. 45 C: the element runs hotter than the
sensor beside it, and that difference goes and comes back within minutes. 2 C/min: what the full power heats at the top; that part stays lost.
Three settings on the same rows (three_settings.csv; healthy = the 341 one-sag rows with a sensor and 92 rows with repeated sags):

| setting | slip found (fault) | new over-fires (worst) | one-sag rows that fault, of 341 | repeated-sag rows that fault, of 92 | saved firings kept / lost | new faults |
|---|---|---|---|---|---|---|
| rule off | 83 | | 147 | 63 | | |
| no fall limit | 0 | 68 (+2.58) | 43 | 44 | 123 / 0 | 0 |
| as first built: 45 C, stored cooling rate | 66 | 10 (+2.58) | 52 | 45 | 113 / 10 | 0 |
| 35 C, no cooling | 81 | 2 (+0.77) | 91 | 56 | 63 / 60 | 0 |
| final | 79 | 2 (+0.77) | 62 | 45 | 103 / 20 | 0 |

The first setting used the stored model's cooling rate over the age of the mean, up to 45 minutes, and kept its 45 C after the return of the
power: on a kiln with a stored model (`okn_nom_L`) it allowed slips of 20 to 40 C. The second loses half of the saved firings.

### A slip after the power is back
A slip of 20 C 100 to 500 s after the end of a 60 percent sag (rows T_) came while the kiln was still climbing back. The trip was put off, the
wait ended, and the fresh window hid it: +1.11 cone (`ok3_1z_B`), +1.06 (`large_1z`), +0.71 (`ok3_3z`). A kiln that is healthy has made up
what the elements lost when the wait ends. So a zone whose trip was put off in this wait faults at its end when the reading is down, against
the 45 minute mean and also against the setpoint, by more than 12 C over the limit above (`sagct_wait_over`). In the healthy rows the excess is
at most 9.8 C, in the slip rows 18 to 21 C. Six rows of four
kilns that ended at +0.39 to +1.11 cone are faults now. 88 slip rows (T_: 20 C, 300 s before, 700 and 1100 s after the start of a sag, in hot starts,
24 of them without a sag) and 32 healthy ones (U_: a sag after a pause, in a hot start) were added for this.
Left over +1 cone because of the rule, five rows, each needs a further coincidence:
- `okn_nom_L`, slip 500 s after the return in the last climb: +1.33 and +1.30 (alone it is a fault at -5.80). The same slip 100 s after the return or
  300 s before the sag is not found without a sag either (+1.29 to +1.32).
- `ok3_1z_B` started at 1000 C, sag and slip within the first 45 minutes: +1.02 to +1.06. The kiln is climbing towards a
  setpoint 40 to 60 C above it, so the reading falls by less than the slip. Not putting off any trip in the first 45 minutes of a firing would avoid them, and fault the healthy hot starts during a sag again (7 of 16 rows). A hot start after a
  power failure is when a weak supply is likely, a slip in the same minutes is not: left as it is.
Asking this on every tick instead of once finds no more slips and loses 31 healthy firings instead of 15 (counted from the logs).

## What the temperature-only attempt (HOLDDIP, branch holddip_parked) found
It recognised a sag from temperature alone. Base faulted 27 of 48 map rows. Thresholds were chosen on the rows
(round 3). A slipped thermocouple on a one-zone kiln looked like a drop: large_1z step 40 C ended +2.73 cone,
15 C +1.07, okn_nom_L slide +2.66. One zone at 80 percent, 5 to 20 min: faults 13 to 1; 60 percent 21 to 13;
0 percent 25 to 22. Real faults were found 1145 to 2336 s later. 400 lines; three reviews found serious
faults; it did not land. The current is a direct witness that the thermocouple is not.

## Limits
- Sags of 20 min or more, 60 percent and below, a third sag in one firing: still a fault by the 25 minute bound or the fall limit.
- Zones without a sensor are judged as before.
- A one-zone kiln that loses a part of its parallel elements (current down 4 to 40 percent) looks like a sag: its fault comes up to 27 min later.
- A slip of about 12 C or less during a sag cannot be told from the sag on a kiln with power in reserve (`okn_nom_L`, +0.77 cone).
- A slide of 0.5 C/min on `okn_nom_L` ends at +2.9 to +3.3 cone with a sag and at +2.2 to +3.5 without one: guard 1 does not see a slide that
  slow (KNOWN_ISSUES G1-SLIDE); without the rule the sag's false fault had ended these firings.
- A pause or resume within the wait drops the end-of-wait judgement (the guards judge alone): a slip in the same minutes is found by the guards or not at all.
- After a pause the 45 minute means are from before the pause: a trip within the first minutes may not be put off (a fault, as without the rule).
  The lead back-off clears them: for 5 minutes nothing limits the put-off of a slip.
- The end-of-wait judgement needs a reading: when the wait ends during a thermocouple gap it is not made, the guards judge alone.
- Thresholds tuned on sim rows, not on a kiln.

## What the reviews changed and asked (2026-12-31)
Changed: the fall limit and the end-of-wait judgement above; a guard 4 trip above the setpoint and a trip in an autotune run are never put
off; the put-off keeps the stuck-reading window (guard 7), the allowance after a pause and guard 8's clock; the end at the reached heat work
clears the guard's trip latch; a faulted zone's last current look ages.
Measured before the last change of the limit, and not changed:
- Guard 4 arms again only when a put-off zone is back in its band. Keeping it armed: 7 of 99 healthy drop rows fault (0 then).
- The fresh window goes to every zone with a sensor, not only to one that was put off. Restricting it: healthy rows with
  repeated sags fault 28 instead of 23 of 42, and slides are not found earlier.
- The 25 minutes are used while a sag shows, also when no guard wanted to trip, so the first two sags of a firing use them up.
  Counting only wanted trips would let a lasting 4 percent shift of a sensor put off a real fault hours later. Kept.
Asked and answered:
- Elements whose resistance rises by 30 or 45 percent to 1100 C are never taken for a sag. The reference follows with a 15 minute lag, so
  a loss under about 0.27 percent a minute (30 percent in under 2 h) stays under 4 percent.
- Only one zone with a sensor: it decides alone, for itself only.
- The waits do not add up without a bound: 25 min here, one put-off by the lead back-off, at most 60 min for G4SAG-WAIT; the
  stall window and the plateau history are not touched by a put-off.
- The self-check pin "WAIT mains -15 percent 30 min" ends 215 s earlier because of the fresh window at the end of the wait: justified.
- No stored normal current is read: only `cur_a` of the live sample, the 1.5 A sensor floor and this firing's own reference.
- `sm_2z` faults on guard 3 after 942 s in its healthy row, without a sag and without the rule: the preset does not fit its program.

## Third review (2026-12-31): the end-of-wait judgement
330 healthy rows on six plants (two sag times, 80 to 60 percent power, 5 to 24 minutes) with something else in the same minutes: a pause, a program that
is lowered, a lid open for 3 minutes, a thermocouple gap across the end of the wait, a step down after the hold, a calibration offset of 15 C either way,
a hot start, sags every 25 or 50 minutes, and a budget that ends inside the sag. Each with the rule off and on.
- Found and cured: a pause of 2 to 5 minutes between the put-off and the end of the wait. The kiln cooled 17 to 37 C in it, the judgement took that for a
  slip and faulted 12 of 80 pause rows (`ok3_1z_B`, `large_1z`, `ok3_3z`, `ok2_3z`; each had a false fault without the rule as well). A resume now drops
  what is owed: none of the 80 rows is faulted by the judgement, all 12 end without a fault, at +0.21 cone or less.
- With the cure no row of the 330 is faulted by the judgement or faults where it did not without the rule; the excess is at most 8.5 C (limit 12).
- A sag in which the current is gone for some seconds breaks the wait off and starts a new one at once; the new one kept the old put-off with its own short
  length. Cured: a new wait starts with nothing owed. The setpoint side of the judgement is now on the scale of the raw reading.
- The judgement only looks at a zone whose trip was put off in the same wait; that trip would have been a fault without the rule.

## Checks of the final code
- Rows without a sag end as with the rule switched off (elements partly dead and shifted sensors excepted, see the table).
- Host tests main, prestart, store_link and the full sim_realexec self-check passed; `.dram0.data` 24882 B (unchanged), executor stack 3392 B.
- tools/negtest.ps1: every mutation of the fall limit, the end-of-wait judgement and its bookkeeping caught (19 mutations; 6 more for the third review).
- final.csv is from before the cures of the third review: 35 of its rows (the 26 with a pause and a current sensor and 9 of the others) run again end the same.
