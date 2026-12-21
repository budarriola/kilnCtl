# WIZSIZE study: a kiln size question in the setup wizard (phase 1, design and measurement only, 2026-12-21)

Status: phase 2 BUILT (section 10). Phase 1 text below is kept as the design record. Harness and prototype: `docs/sim/wizsize/`.
Background: KNOWN_ISSUES AUZ-01, `docs/sim/firstheat/README.md` (study closed 2026-12-20 because the wizard stored no size), owner decision 2026-12-21
(ask the kiln size now) and 2026-12-20 (use the wizard's size and power for the first autotune heat).

## 1. Summary

* The wizard asks one optional thing: how big the inside of the kiln is. Stored as a volume in liters (one number), entered as shape plus inside
  dimensions (inches when the display unit is F, centimeters when it is C). Power is NOT a new question: the whole-kiln power is already
  available (sum of the zones' `coil_power_w`, else the Pico's whole-kiln nameplate `max_expected_power_w`, else a stored measured current times the
  mains voltage). No size, or no power: autotune behaves exactly as today.
* Expected first-heat rate `R_est = 120 x P_kW / V_liters` (C per minute). Only when `R_est` is above 20 C/min the first heat is limited
  (the on-seconds budget of the firstheat prototype). Calibration: the owner's kiln (about 197 liters, 10.5 kW, measured 6 to 7 C/min), a single data point.
* Measured in the sim (section 5): the small fast presets that abort today (40 of 70 runs on this base) abort 0 of 70 with the limit and a correct
  entry; the owner presets are bit-identical (same hours, same results, same text) with a correct entry, with the size wrong by 2x, and with size 2x
  and power +30 percent together (2.6x). Size unknown: bit-identical.
* Cost of a wrong entry is time (closed-loop overshoot at most +1.69 C against the unlimited run; nothing is claimed beyond what was measured): a slow kiln wrongly entered as fast changes the whole autotune run by about -1.1 to +1.5 hours on 13 to 16
  hour runs (section 6); a fast kiln entered as slow keeps today's behaviour (aborts return only when the rate is under-estimated more than about 3x).
* Storage recommendation: a `uint16_t kiln_volume_dl` in the 2 padding bytes of `zones_cfg_t` (zones config 29 to 30), 0 = unknown. No new RAM,
  no new URI, no Pico change. Alternative: its own cfg-FS file (section 3.6).

## 2. The question (deliverable a)

Where: wizard step 2 ("Zone count & thermocouple channels", the physical-kiln step) gets a second section "Kiln size (optional)". Not a safety step,
not part of any readiness key, so a kiln set up before this question exists is not made "incomplete" and nothing is blocked.

What it asks, in plain words (F unit shown first, C unit in brackets):

> **How big is the inside of your kiln?**
> The controller uses this at the very start of the first autotune, before it has seen how fast your kiln heats, to avoid pushing too much heat in.
> You can skip it; autotune then uses its standard start.
>
> ( ) Round or many-sided, loaded from the top
> ( ) Square or rectangular, loaded from the front
>
> Width across the inside, wall to wall: [ 23 ] in  ([ 58 ] cm)   (rectangular: "Width" and "Depth", two boxes)
> Height inside: [ 29 ] in  ([ 74 ] cm)
> That is about 197 liters (7.0 cubic feet).
> ( ) I know the volume: [ ] cubic feet  ([ ] liters)
>
> Heater power: 10.5 kW (from your zone settings).   or   Not entered. Fill in each zone's heater power on the Zones page so the kiln size can be used.
> [Save size]  [I do not know]

Rules:

* Shape only decides the volume formula: round and many-sided `pi/4 x W^2 x H` (an octagon is 5 percent smaller than its circle; ignored),
  rectangular `W x D x H`. The shape is not stored; the page computes the volume and stores only the volume. Re-opening the page shows the volume
  (and the dimension boxes empty), because the dimensions cannot be recovered; this is stated on the page ("Saved: about 197 liters").
* Units (decision requested, section 8): lengths follow the selected temperature unit, the same rule as temperatures: F selects inches and cubic feet,
  C selects centimeters and liters. Storage and the API are liters; the page converts (new `kcUnit` length helper in `app.js`).
* Validation: volume 1 to 5000 liters (0.04 to 177 cubic feet); each dimension 10 to 400 cm (4 to 160 in). Out of range: "That size does not look
  right. Measure the inside of the kiln, wall to wall, and enter inches (or centimeters if the display unit is C)." A power-to-size ratio above
  1 kW per liter shows "Check the size and the heater power: this would be a very small, very powerful kiln." and still saves (warning, not refusal).
* Power: stays optional. The first heat needs only the whole-kiln power. Sources, first that exists wins:
  (1) sum of `coil_power_w` of the zones when every driven zone has one; (2) the Pico's `max_expected_power_w` (the whole-kiln nameplate; the ESP reads it over
  the link when the run starts; today it is cached on the Pico only); (3) mains voltage x the stored measured current (setup sweep or CT) when both exist.
  A measured value can stand in. Stale low values (owner 2026-12-20: stored 7.6 A, real about 13 A) under-estimate the rate, and an under-estimate only
  moves toward today's behaviour (section 6), so it is allowed as a fallback. No source: no limit.
* The question is also available outside the wizard (Zones page, a "Kiln size" box next to the zone power fields, same POST) so it can be set later.

## 3. Storage (deliverable b)

### 3.1 Recommended: two padding bytes of `zones_cfg_t`

`zones_cfg_t` starts with six `uint8_t` (`version` .. `safety_tc_type`) followed by `zone_cfg_t zones[]` (4-byte aligned), so bytes 6 and 7 are padding. Precedent:
`tc_sheath_tau_s` (zones 26 to 27) used per-zone padding the same way. New field `uint16_t kiln_volume_dl` (tenths of a liter, 0 = unknown, 10 to 50000):

* `sizeof(zones_cfg_t)` and every offset unchanged; blob stays under `ZONES_CONFIG_BLOB_MAX_SIZE` (1152). No new static RAM; the RAM budgets
  (.dram0.data 24866 / 25000, .dram0.bss about 63600 / 65700) are unaffected. No new task stack: the field is written through the existing zones
  POST / backup import path, which already holds the config lock and the save barrier.
* `ZONES_CFG_VERSION` 29 to 30, because v29 blobs hold undefined bytes in the padding: `zones_cfg_step_v29_to_v30` zeroes the field (unknown), the
  frozen v29 layout is kept for decoding, `ZONES_CFG_FIELDS` (the completeness table in `zones_config_accessors.c`) gets a `U16` row between
  `safety_tc_type` and `zones` (the table asserts offsets against a shadow struct), a `zones_v29.bin` golden joins the cfg_blobs set.
  Existing configs therefore load with size unknown and behave exactly as today.
* Kiln configuration slots hold the opaque zones blob, so size travels with a slot and with `kiln_configs[].package` in a backup. Consequence: applying a slot
  saved before this feature (migrated v29 blob) sets size back to unknown. That falls back to today's behaviour, not to a harmful one; the wizard shows
  "not entered" again. If the owner prefers size to be independent of slots, use 3.6.
* HTTP: `GET /api/zones` top level gains `"kiln_volume_l"` (number, 0 = not set, one decimal); `POST /api/zones` accepts form field `kiln_volume_l`
  (omit preserves, the `tc_sheath_tau_s` / `max_simultaneous_relays` convention; 0 clears; out of 1..5000 is 400). Flows through the existing
  top-level global-field parser (`zones_http_post.c`, next to `pc_link_abort_silence_ms`), so no new URI handler (the URI cap check is unaffected).
* Backup / restore: export adds top-level `"kiln_volume_l"` next to `safety_tc_type` in `backup_export.c`; import reads it as optional (absent = leave as is, so
  old backups restore unchanged), range-checked, applied in the same commit as the zones fields with the existing snapshot rollback.
  A backup round-trip test and an old-backup (no field) test are required.
* Pico: not needed. The limit runs in the ESP bootstrap PI; nothing is sent to the Pico (no SET_PARAM id, no link version change). The Pico's own
  S1/S2 guards are untouched. Only the existing read of `max_expected_power_w` (a GET_PARAM) is used.

### 3.2 Files a phase 2 touches

Firmware (`firmware/KilnFW/App/drivers/`):
`persist/zones_config_json.h` (field, version define, frozen v29 types, static asserts), `persist/zones_config_json.c`, `persist/zones_config_migrate.c`
(v29 to v30 step, expiry floor note), `persist/zones_config_accessors.[ch]` (getter/setter with bounds, `ZONES_CFG_FIELDS` row, snapshot),
`persist/zones_config_convert.c`, `persist/zones_config_store.c` (only if the save path lists fields), `persist/kiln_cfg_store.c` and
`kiln_cfg_swap.c` (slot decode of a v29 package: tests and comments, no layout change), `persist/zones_http_internal.h`,
`http/zones_http_get.c`, `http/zones_http_post.c` / `zones_http_post_parse.c`, `http/backup_export.c`, `http/backup_import.c`,
`http/setup_wizard_page.html` (step 2 section, length units, `WIZARD_STEPS` unchanged), `http/zones_page.html` (box), `http/app.js` (`kcUnit` length and volume),
`control/autotune_boot_pi.[ch]` (new `expected_rate_cpm` input to `boot_pi_init`, the budget in `boot_pi_cap_duty`), `control/profile_executor_at_boot_pi.c`
(`at_bp_run_init` passes it), `control/profile_executor_run.c` (compute at start), `http/dashboard_autotune_http.c` (start warning text; no `snprintf` in the
httpd walker, see the AT-FIT finding), `safety/safety_link*.c` (one read of the Pico nameplate at start, only if source 2 is wanted).
Tests: `test/test_zones_blob_golden.c`, `test/test_zones_http.c`, `test/test_backup_import.c`, `test/test_kiln_cfg_store.c`,
`test/cfg_blobs/zones_v29.bin` (+ `.md`), `test/test_setup_wizard.js`, `test/test_kcunit_conversion.js`, `test/sim_autotune_e3q.c` (production knob replaces the env
knobs), a new `test/test_autotune_boot_pi_firstheat.c`.
PcTools: `src/kilnctrl/config_convert.py`, `cfg_convert.py`, `zones_http_client.py`, `tests/test_config_convert*.py`, fixtures `zones_cfg_golden.txt`.
Docs: `docs/SETUP_WIZARD.md`, `docs/AUTOTUNE_ALL_ZONES.md`, `docs/CONFIG_MIGRATION_CHAIN.md`, `docs/WEB_STATUS_KEYS.md` (status key for "first heat limited"),
`docs/KNOWN_ISSUES.md` (AUZ-01), `ROADMAP.md`. SaftyFW: none.

### 3.3 Existing kilns

Size reads 0 (unknown) after the migration; the question appears in the wizard as "not entered", never as a missing setup item, never blocks a start.
Unknown size: `expected_rate_cpm = 0`, the limit branch is not entered (measured bit-identical, section 5).

### 3.6 Alternative: its own cfg-FS file

A tiny file like `witness_off.bin` (own validator, route, backup section, kiln-scope reset list). Independent of kiln slots, no zones version bump, no
migration step; costs a new URI handler (cap check), a new store module and validator, and one more place the backup must cover. Recommend 3.1 for fewer
new moving parts; 3.6 only if the owner wants size to survive applying an older slot.

## 4. Use (deliverable c, method)

Rate: `R_est = K x P_kW / V_L`, K = 120 C-liter per minute per kW. The owner kiln: 10.5 kW / 197 L (23 in round x 29 in; if the owner's kiln is
rectangular the volume differs, state the real inside) gives 6.4 C/min, measured 6 to 7 (sim `owner_real` 6.4). One calibration point only; the constant
is an open item (section 8). Where the formula lands for real kilns:

| kiln | volume | power | R_est C/min | limited (above 20)? |
|---|---|---|---|---|
| owner, 23 in round x 29 in, 3 zones | 197 L | 10.5 kW | 6.4 | no |
| 1 cubic foot test kiln | 28 L | 3 kW | 12.9 | no |
| tabletop, 8 L | 8 L | 2 kW | 30 | yes |
| enamel / jewelry, 2 L | 2 L | 1 kW | 60 | yes |

The gate (20 C/min, equal to 167 W per liter) catches the tiny, very hot-rodded class that AUZ-01 shows, and leaves every normal brick kiln alone. A light
ceramic-fiber kiln of the same size and power is faster than the formula says; it is then under-estimated and falls back to today's behaviour (not
protected, not harmed). A second question (brick or fiber) would add protection; it needs real data (section 8).

Limit (`firstheat_proto.patch.txt`, rule 2, unchanged for this study): before the first response is measured (`resp.l_meas_s <= 0`, no k'), the heater on-time since
the first pulse is capped at `B x (1 + floor(t / 120 s))`, `B = 6 C / (R_est / 60) = 360 / R_est` seconds; above the cap the duty is 0. On a kiln at 60 C/min that
is 6 s per 2 minutes, below the 10 s minimum on-time, so it is one 10 s pulse per budget round. After the first response everything runs as today. Rounds of 120 s
and 240 s gave identical results.

Sim-only switch: the patch adds `g_fh_rule` (default 0, today's code path) and env knobs `KILN_FH_RULE`, `KILN_FH_RREF` (20), `KILN_FH_RISE` (6), `KILN_FH_ROUND`,
`KILN_FH_PERR` / `KILN_FH_SERR` (the entered power / size error factors), `KILN_FH_PABSENT` (size unknown). The sim has no kiln volume, so the "entered size" is the
volume that gives the true full-power rate at the entered power; `SERR` multiplies it, so size errors and power errors both appear as a rate error factor
`PERR / SERR`. The patch is NOT applied to production here (it adds a global in `autotune_boot_pi.c`); apply with `git apply wizsize_proto.patch.txt`
on origin/dev (908effa96). Build: `build_host_tests.ps1 -Only sim_autotune_e3q -OutDir <dir>`; run `python wz.py <small|full|owner> <outdir> <tags>` with
`FH_EXE=<exe>`; tables `tab.py`, `an.py`.

## 5. Measurements (deliverable c)

Base: origin/dev 908effa96 plus the patch, bring-up only (`KILN_E3Q_FIRE=0`). Small presets: 7 presets x 10 seeds (70 runs); full set: 26 presets x 3
seeds (78 runs); owner set (`owner_real`, `_fast`, `_slow`, `small_tau30`, `small_tau60`): 3 seeds. "ab" = autotune aborted by a bring-up guard
(g3 on all five presets that abort). "over" = largest bring-up overshoot of any zone above its bring-up setpoint, C, median / max of the runs.

Note: the base here aborts 40 of the 70 small runs (the 2020-12-20 record measured 59; dev has moved since, this study is on dev 908effa96). The earlier
"70 of 70" and "59 of 70" figures are not reproduced.

Small fast presets (R from the firstheat record, C/min):

| preset | R | base ab, over | with limit, correct entry ab, over |
|---|---|---|---|
| small_tau15 | 133 | 10/10, 46.8 / 47.2 | 0/10, 39.3 / 40.3 |
| small_tau15_b20 | 134 | 10/10, 46.9 / 47.4 | 0/10, 39.5 / 40.1 |
| small_tau30_b50 | 73 | 10/10, 22.9 / 46.8 | 0/10, 19.2 / 38.9 |
| small_tau30_pwr1p5 | 110 | 10/10, 42.3 / 42.7 | 0/10, 28.7 / 29.2 |
| small_tau30_pwr0p7 | 52 | 0/10, 12.1 / 23.3 | 0/10, 11.4 / 17.1 |
| small_tau60_pwr0p7 | 27 | 0/10, 5.3 / 42.9 | 0/10, 4.3 / 28.2 |
| small_tau60_pwr1p5 | 58 | 0/10, 18.6 / 18.9 | 0/10, 17.5 / 18.2 |
| all 70 | | 40/70, 22.9 / 47.4 | 0/70, 19.1 / 40.3 |

Aborts vanish, but the overshoot does not: one 10 s minimum pulse on a 133 C/min kiln is already about 22 C, so about 39 C of the bring-up overshoot is the
first pulse plus the lag, not the budget. The limit removes aborts and the repeat pulses; it cannot make a tiny kiln gentle without a shorter minimum on-time
(not part of this study; relay and SSR zones both floor at 10 s, `heater_output.h`).

Presets in the full and owner sets (`over` median / max, hours = mean finished autotune run):

| preset | R | base | limit, correct entry | limit, 2.6x over (size half, power +30 percent) |
|---|---|---|---|---|
| owner_real | 6.4 | 0/3, 15.7 h | identical | identical |
| owner_real_fast | 7.2 | 0/3, 15.1 h | identical | identical |
| owner_real_slow | 5.2 | 0/3, 15.3 h | identical | identical |
| big and hold presets (R 4.4 to 12.4) | | 0/3, 12.2 to 15.5 h | identical | see section 6 |
| size_90min_3z | 14.2 | 0/3, 12.3 h, over 4.0 / 18.9 | identical (below the gate) | 12.3 h, over 3.9 / 18.2 |
| size_20min_1z | 54 | 0/3, 13.7 h, over 13.4 / 13.5 | 13.1 h, over 14.3 / 14.5 | same |
| small presets (full set, 3 seeds) | | 12/78 aborts overall | 0/78 | 0/78 |

"Identical" means every output line of the preset (ticks, hours, flags, K_i, w_i, the result text) equal between the runs; checked as a text diff of
the owner set with `FH` lines removed (`an.py`). With size unknown (`KILN_FH_PABSENT`), the whole output of the small, full and owner sets is identical to
base apart from the `FH` diagnostic lines (small 70 runs, full 78, owner 15). Not all small presets improve: `size_20min_1z` over median +0.9 C
(13.4 to 14.3), and `small_tau60` in the owner set +3.2 C median (7.6 to 10.8) but a lower maximum (24.3 to 19.1).

## 6. Wrong entries (deliverable c)

Rate error factor = (entered power / true power) / (entered size / true size); above 1 the rate is over-estimated. 10 seeds on the small set, 3 on the
full and owner sets. "Aborts" = autotune aborted of 70 small runs (base 40). Hours are the finished autotune run, per run, positive = longer.

| entry | factor | small aborts | owner_real / fast / slow | big, hold and size presets (full set) |
|---|---|---|---|---|
| correct | 1 | 0 | identical | identical |
| power +30 percent | 1.3 | 0 | identical | not run on the full set (below the gate, as the 1x row) |
| size half | 2.0 | 0 | not run (6 to 7 C/min x 2 stays below 20) | identical except big_dead_time_x2 +0.0 h mean (max +0.2), size_90min_3z -0.13 h, size_20min_1z -0.6 h (over +0.7 C) |
| size half and power +30 percent | 2.6 | 0 | identical (all 9 runs) | 48 of 78 runs differ (the small presets plus the big list below); big presets -0.17 to +1.5 h, over never worse by more than 0.7 C |
| size one quarter | 4.0 | 0 | owner_real 1 of 3 runs -0.7 h, owner_real_slow 2 of 3 runs -1.1 h, owner_real_fast identical | not run |
| size x2 | 0.5 | 1 (small_tau30_pwr0p7, 52 C/min) | not applicable | not run |
| size x2 and power -30 percent | 0.35 | 1 (small_tau30_b50, 73 C/min) | not applicable | not run |
| size x4 | 0.25 | 20 (tau30_b50 and tau30_pwr1p5 abort again, all 20) | | |
| size x10 | 0.1 | 40 (identical to base: every rate under the gate) | | |
| size unknown | none | 40 (identical to base, all output lines equal) | identical | identical |

The 2.6x row on the big presets (mean, max of the runs that differed, hours): big_uncoupled 0.0 / +0.1, big_uneven_power70 -0.1, big_top_loss_x1p5 0.0 / +0.4,
big_dead_time_x2 0.0 / +0.2, big_underpowered_top 0.0 / +0.1, big_coupling_strong +1.3 (1 run), big_coupling_vstrong +0.17 / +0.2, asym_unc_power70 -0.17 / +0.1,
asym_unc_toploss +0.07 / +0.7, size_3h_3z +1.5 (1 run), size_6h_3z +0.25 / +1.1, size_90min_3z -0.05 / +0.2. Runs are 12 to 16 hours, so the worst seed is about
+10 percent and the mean about 0. Bring-up overshoot on the big presets changed by 0.0 to -0.8 C. Nothing aborted. The cost of treating a slow kiln as fast is
therefore a few minutes of cautious pulses at the start (the budget ends at the first measured response, typically 2 to 5 minutes), plus a path-dependent
shift of the later run of about plus or minus an hour that is not a systematic slowdown (the owner presets get shorter, not longer, at 4x).

Under-estimate (a fast kiln treated as slow): the protection is lost gradually, never worse than today. A 2x under-estimate (size x2) leaves 1 abort of 70, 4x
leaves 20, 10x leaves 40 (= today, identical text). So the limit fails toward today's behaviour, not toward more heat. A size or power error large enough to
move a normal kiln across the 20 C/min gate needs a factor of 3 or more (owner 6.4 C/min, the nearest normal kilns 12 to 14 C/min).

## 7. What the user sees (deliverable d)

Wizard: section 2 above. Further wording:

* Saved: "Kiln size saved: about 197 liters (7.0 cubic feet). Autotune will use it for the first heating." Cleared: "Kiln size cleared. Autotune uses its standard start."
* Not entered, shown on the autotune start screen only as a quiet line: "Kiln size not entered. Autotune uses its standard cautious start."
* Start warning (only when the limit applies; added to the existing `warning` text of the autotune start reply):
  "This kiln looks small and fast for its heater power (about 60 F per minute expected). To avoid heating too hard before the controller has seen the kiln
  respond, the first heating is done in short pulses. The first step takes a few minutes longer."
  The rate is shown in the selected unit (a rate in F or C per minute). No warning when the limit does not apply.
* If the size and power look inconsistent with what the first pulse shows (rate far from the estimate), nothing is said; that is not in this design.

## 8. Open choices needing a ruling

1. Length unit rule: lengths follow the temperature unit (F gives inches and cubic feet, C gives centimeters and liters). Recommend yes.
2. Storage: zones padding (3.1) versus own file (3.6). Recommend 3.1.
3. Gate 20 C/min and K = 120 from one real kiln. Recommend ship with these; add a brick / fiber choice only when data from a real fiber or tiny kiln exists
   (AUZ-01 reopens "with data from a real small kiln"; the wizard now collects the size, so data can start arriving).
4. Power source (3) (stored measured current) as fallback: recommend yes (errors fall toward today's behaviour).
5. Whether a rate far above the estimate seen at the first response should raise a warning or stop (not designed).

## 9. Not run

Production build, target build, host tests other than `sim_autotune_e3q`, any real kiln. FIRE=1 (closed-loop firing quality after autotune) was not rerun: the
change is only before the first response. Kp/Ti pairing after a limited start was not compared. Tube above 60 s untested (as in the firstheat record).

## 10. Phase 2 result (as built, 2026-12-21)

Status: BUILT. The rulings were applied: lengths follow the temperature unit, storage is `kiln_volume_dl` (uint16) in the zones config padding (version 29 to 30, 0 = unknown), K = 120 with the 20 C/min gate, no brick or fiber question, measured current is the last power fallback for this estimate only, and the question is optional and never blocks anything. Section 8 is closed by these rulings; section 9 items stay as listed.

Production behaviour is described in `docs/AUTOTUNE_ALL_ZONES.md` (WIZSIZE paragraph). Measurements below use the production code in the sim with the entered volume chosen so that the estimate equals the plant's true full-power rate at 10.5 kW (env `KILN_WZ=1`; wrong entries: `KILN_WZ_PERR`, `KILN_WZ_SERR`). Analysis script: `docs/sim/wizsize/an2.py`.

* 7 small and fast presets x 10 seeds (open loop, no firing): size unknown aborts 40 of 70; correct size 0 of 70; size entered half the true value 0; entered twice the true value 1; power +30 percent 0; power -30 percent 0. Hours on runs that finish both ways: correct entry mean -0.06 h (range -2.70 to +3.20), half +0.04, double +0.43, power -30 percent -0.05.
* Closed loop (firing on, 7 presets x 3 seeds): unknown aborts 12 of 21 (identical to origin/dev); correct, half, power +-30 percent 0 of 21; double 1. Guard trips 0 everywhere. On the 9 runs that finish both ways the over-shoot change is mean -0.02 C (max +1.69 C), under-shoot at most +0.11 C. The 9 runs that newly finish overshoot the oracle by mean 3.2 C, worst 6.8 C: this is the remaining tiny-kiln minimum-pulse overshoot (KNOWN_ISSUES AUZ-01).
* All 26 presets x 3 seeds (open loop): unknown 12 aborts of 78; correct entry 0; 20 runs differ, all in the 7 small presets, the other 19 presets are identical. Finished-in-both hours mean +0.16, range -1.20 to +2.30.
* All 26 presets x 3 seeds with a wrong entry: size half 0 aborts, size double 1 abort, power +30 percent 0, power -30 percent 0 (unknown: 12 of 78). Only the 7 small presets ever differ from the baseline. "Size double 1/70 vs unknown 40/70" measures the sensitivity to a rate error with ONE calibration point (K = 120, the owner's kiln); it is not a second validation of K.
* Review fixes 2026-12-21: the limit arms only on a cold start (first reading within 40 C of ambient) and ends on a 1 C rise from the running minimum since arming; the on-seconds cap is also applied inside the heater window. Not re-simulated (the sim harness starts cold and warms monotonically, so the measured rows are unchanged by construction).
* Size unknown is byte-identical to origin/dev: default `sim_at_e3q` output (4464/4464), `sim_at_m1` (5384/5384), `sim_tube_study` (286 checks) all identical.
* With a size entered the 7 limited small presets finish instead of the pinned 5-of-5 aborts, so the e3q gate treats them as REPORT-only in that mode (the pin on k_exp is skipped); no shift bound was loosened (`check_e3q_shift_bounds.ps1 -Base origin/dev` passes).
* Target build: `.dram0.data` 24866/25000 and `.dram0.bss` 63600/65700 unchanged; deepest httpd path 4576 B and executor path 3440 B unchanged.
