# G4WORN-STEEP: a worn healthy kiln that falls together ended in guard 4 (2026-12-31, built, host-simulated, not kiln-verified)

Base origin/dev cd99ce136. Real executor (`sim_realexec`), runner `data/g4steep/g4s_run.py` (adds a 10 s trace and a per-zone trip summary), clause numbers `g4s_clauses.py`, comparison `g4s_cmp.py`, fault list `g4s_genfault.py`. Result: **built** (candidate C2 with one added bound, see 3): `plateau_steep_kiln` in `profile_executor_plateau.h`, asked in `finish_short_plateau_end`.

## 1. Measure on dev
128 healthy rows (`r1_dev_rows.csv`: the review's plain worn rows of `ok3_3z` / `own2_3z` / `ok_3z` with gains B, plus 96 new rows on `ok3_3z` and `large_1z` (one zone), power 0.70 to 0.95, cones 04 / 6 / 10, hold 10 / 60, sensors on and off). Rows on plants this harness cannot rebuild (`ok_high`, gains Bhard / Bsoft) were left out.
- 10 guard 4 faults on dev, all `ok_3z` (variant 3) or the weak-zone rows, none on `large_1z` or `ok3_3z` at these powers (seed 1): `r2_guard4_faults_dev.csv`.
- Why each faults (executor values at the trip, zone 2 = the top zone, always at its rail, duty 1.0; the middle zone is held by the lead back-off, duty 0.4 to 0.5; own climbs of the last two 10 minute windows, peers' mean and best last climb, C):

| row | own | peers mean / best | refused by |
|---|---|---|---|
| 0.82 c6 h10 | +1.0 / -3.7 | -3.3 / +0.1 | a peer holds (not every zone sags) |
| 0.88 c6 h10 | -1.7 / -2.3 | -4.1 / -3.5 | better than best peer by 1.2 |
| 0.88 c10 h60 | +1.0 / -3.8 | -6.0 / -4.8 | better by 1.0 |
| 0.88 c10 h10 | +2.7 / -4.1 | -8.2 / -6.1 | better by 2.0, own climb 2.7 |
| 0.88 c6 h0 | -2.0 / -2.6 | -5.0 / -4.2 | better by 1.6 |
| 0.88 c10 h0 | +0.1 / -5.5 | -8.2 / -6.9 | floor -5, better by 1.4 |
| 0.82 c10 h60 | +1.1 / -5.3 | -9.4 / -7.5 | floor, better by 2.2 |
| 0.85 c10 noise 2 | -0.2 / -6.6 | -8.6 / -6.6 | floor |
| weak zone 0.9 c6 | +0.8 / -5.7 | -10.9 / -8.8 | floor, better by 3.1 |
| weak zone 1.0 c10 | +1.1 / -5.1 | -13.2 / -12.0 | better by 6.9 (the strong zones, held back by the lead back-off, fall 12 to 15) |

Common cause: the zones do not fall alike. The zone at its rail falls 2 to 6 C per 10 min; the held-back middle zone and the weaker outer zone fall 3 to 15. The fixed bounds (1.0 better than the best peer, -5 floor) are exceeded by the spread the back-off itself creates. A spread bound taken from the zone's own earlier spread (idea a) cannot work: before the turn-over the spread is 0.1 to 0.2 C in the weak-zone rows. All rows have heat work far under plan (cone -6 to -12), so "finished short" is the right end.

## 2. Candidates (prototype, same rows and 134 real-fault rows)
Common: guard 4 rail and current rules, peers rules and the later steps (stuck reading, pulled, go-on, heat work) unchanged; the accept is added where the shape test refuses with peers (the sag rules are not asked with peers).
- **C1** = (b)+(c): own last climb under -0.2, own previous climb at most 3.0, own fall at most 0.42 x the zone's natural cooling rate (the sag rules' own fraction, the zone's model, no stored current, no ageing figure), no peer climbing over +1.0, every peer sagging or at duty 0.85 or more.
- **C2** = C1 without the peer-duty term (every peer sagging). Same 7 healthy rows as C1, fewer fault rows changed (3 against 8): better.
- **C3** = the worn clause with the -5 floor replaced by the model fraction: fixed 0 of 10, dropped (its data is not kept).

## 3. Built: C2 plus "not worse than the peers' mean"
`plateau_steep_kiln(climb, peer_mean, peer_best, nat)`: the zone's last 10 minute climb and the best peer's are both under -0.2 C (every zone sags), the zone's previous climb is at most 3.0 C, the zone is not worse than the peers' mean by more than 0.25 C, and its fall is at most 0.42 x natural cooling x 10 minutes (natural cooling = the zone's stored model, else the default curve; no stored normal current, no element-ageing figure). The first self-check of plain C2 broke three pinned real-fault rows that the 134-row set did not contain: sliding thermocouple 0.6 C/min on `brtf6slow` (guard 4 fault became finished at the same second), the small-element veto row, and the 0.2 C/min slide row on three zones (fault 38143 s became 44776 s, 1.8 h later). A sliding thermocouple falls alone, worse than the peers' mean; the bound the worn clause already uses (0.25) refuses it, and costs none of the 7 healthy rows (the top zone there is 1 to 7 C better than the peers). With it the self-check passes (0 failed).

## 4. Result of the final code (`r1_c2.csv` healthy, `fF_c2.csv` faults; base `r1_dev_rows.csv`, `fF_dev.csv`)
- 128 healthy rows: **7 of 10 guard 4 faults gone** (5 finished: cones -0.4 / +0.23 / -1.2 to -1.6; 2 finished short: -2.1 / -1.3 / -3.3 and -5.3 / -4.8 / -6.2), no new fault, nothing over +0.35 (largest +0.27, the plan's own). The other 3 stay faults: one peer holds (weak zone beside a holding zone), noise 2 C row (fall 6.6 over the bound), weak zone at full power cone 10 hold 10 (changes from guard 4 to guard 2, see below). The healthy full-power rows that never faulted are identical.
- 134 real-fault rows: 132 identical. Two change: pulled thermocouple on the worn kiln (the dev fault was the healthy trip, as in G4WORN 13.8), and **healthy kiln, zone 0 thermocouple slipped -15 C at 1000 C: fault at 8.76 h becomes finished at 12.75 h with cones -0.33 / +0.16 / -0.94** (owner ruling 2026-12-31: accepted, the ware is better off; the bottom zone ends 0.94 cone under the plan, not within 0.35). The 0.3 C/min slide rows of C1 no longer change.
- Guard 4 to guard 2 row (`H2_ok3_3z_1.0_w0.85_z2_c10_h10`): the top zone (weak element, 0.85) is accepted as finished short, but the end is put off by the lead back-off deferral, and 63 s later guard 2 (wrong direction) trips on the bottom zone: heating commanded while it falls 1.20 C per minute (second window), the strong zone held back by the lead back-off. It stays a fault, now labelled guard 2, at the same hour (16.99 h).

## 5. Checks
Host: `test_plateau_shape` section "G4WORN-STEEP" (accept; best peer holds +0.1; best peer flat -0.1; own fall over the model bound; no peers = NAN; NAN / 0 natural cooling; previous window still climbing 3.5; own flat; own climbing; worse than the peers' mean; within 0.25), main host test exe passed and `test_profile_executor_prestart` pass on the final code (`profile_exec_status_t` unchanged, `test_profiles_http` not rerun). Without a stored model the default natural-cooling curve applies (`exec_zone_natural_cool_rate`); a one-zone kiln has no peers, `plateau_peer_climbs` fails and the rule is never asked (unchanged, pinned by the self-check one-zone rows). `sim_realexec` self-check: all passed (0 failed), including the new row `ok_3z at 88 percent, cone 6` (finished at 52389 s, no trip, cones -0.40 / +0.23 / -1.19). Negative tests (`tools/negtest.ps1`, `test_plateau_shape`): peer sag dropped, own sag dropped, previous-climb bound dropped, worse-than-mean bound dropped and model fall bound dropped were caught; the sixth mutation (`nat > 0` guard removed) was MISSED because the guard was redundant (a rate of 0 or less already bounds the fall at 0 or less, NAN compares false), so the guard was deleted. The call site is tested in `test_steep_kiln_end` (section 6). Target build OK (`KilnCtrl.bin` 3926160 bytes), `.dram0.data` 24882 B of 25000, executor stack depth 3376 B (budget check OK, honest free 2572 B).
Limits: ok_high / Bhard / Bsoft plants not reproduced; one seed; the dead mains leg rows (`leg`) are ONE dead zone, not two: `RX_ALSO_ZONE` is ignored without `RX_ALSO` (two dead zones: see 6); `ok3_3z` without current sensors trips guard 3 at 0.4 h on every build (known item G3EARLY2); the three remaining faults above.

## 6. Review on the merged batch (dev 05fc41024 plus SAGCT, STEPCLOCK, HOLDBALANCE, PLAN-RELAYSTEP, HOTSTART-MODEL)
Two changes to the rule, both in `steep_kiln_end()` (`profile_executor_relay_io.c`):
- **Mains sag.** The rule was asked before `sagct_put_off()` and ended firings that SAGCT carries through: `ok3_3z` at full power, cone 10, sag to 0.8 for 10 minutes, ended 2.7 h early at -0.88 / -0.27 / -1.81 instead of -0.40 / +0.21 / -1.32. Now it leaves the trip to SAGCT whenever SAGCT would put it off, and speaks only for a trip that is not put off.
- **Guard 4 only.** A middle thermocouple that slides 1 C per minute on a strong kiln (`nom_3z`, held-back peers fall too) tripped guard 1, the rule accepted it, and the end put off by the lead back-off heated on for 15 minutes: true error +3.78 became +4.83 cones (a second row +2.72 to +3.78). No firing was carried on by the rule after a guard 1 trip, so guard 1 trips are as before the rule. Cost: two healthy cone 10 rows with a sag on arrival at the peak stay guard 1 faults at the second they would have ended finished short.

Same merged code without and with the rule, final version:

| Rows | Changed by the rule |
|---|---|
| 160 worn or full-power kilns with a sag near the peak or in the hold | 19 faults become finished short, nothing else changes |
| 60 of SAGCT's 713 saved rows (all whose ending differs from its saved table or that are newly over +0.35) | 22 faults become finished short at the same second, nothing else changes |
| 168 lost, partly lost or returning supply rows, with and without current sensors, one to three dead zones | 2 change: supply at half power for good (current still flows). Every supply without current stays the fault it was |
| 144 rows: lid, pause just before, controlled cooling, a zone that follows, a lost thermocouple | 5 guard 4 faults become finished short (worn kiln, opened lid or lost thermocouple), nothing else changes |

- The saved `fF_c2.csv` is from before the bound "not worse than the peers' mean": its row `F_healthy3_slide03_z0_at1120_ct` is a fault in the final code, as on dev.
- The other differences between SAGCT's saved table and the merged batch come from HOTSTART-MODEL (59 of the 60 rows are identical up to the commit before it): the first firing after a power-up now runs as every later one did. Both directions occur. `stay_nom_3z_p0.8` (+0.28 / -0.60 to +0.44 / -0.47) is HOLDBALANCE.
- `test_steep_kiln_end` (12 endings on the executor's side) and `tools/negtest.ps1`: 8 of 8 call-site mutations and 6 of 6 of the shape rule caught.
