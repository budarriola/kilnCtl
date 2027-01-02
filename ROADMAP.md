# kilnCtl Roadmap — both processors

> **Status:** planning · **Last reviewed:** 2026-10-05. The dated status log
> that used to fill this block (2026-08 through 2026-09-28, about 2300 lines) was
> moved verbatim to `docs/ROADMAP_STATUS_LOG_2026-09.md`, together with every
> index row this pass removed or replaced; nothing was deleted. Landed since
> 2026-09-28, in git order: the `network_get_ip_config`/`network_set_ip_config`
> MCP tools; `debug_reset` verifies the ESP answers afterwards; the first live
> `ota_matrix_run` (OT-B01 PASS on rerun, `sw_reset` of both processors does not
> latch S6a); stack-margin raises for `info_uart_bridge` and `lvgl` plus new SK
> baselines; the LCD Edit-firing page and the LCD Discard/Save as/Overwrite
> decide page (LCD-22..25 PASS on the bench); the Pico's reported active slot now
> decides the next auto-update slot; `flash_recovery` (JTAG write of the
> `recovery` partition only); and the recovery image rework waves W1-W4
> (hold-off relays, LCD status page, streamed ESP upload, Pico relay from a PSRAM
> copy) plus the recovery-image MCP tools (`40c04dfd`). Landed 2026-10-02 afterwards, listed in `docs/COMPLETED_2026-10.md`: A3, S7, recovery entry, Pico bootloader hardening, recovery hardening and the unauthenticated LCD-passphrase recovery AP. Bench-verified 2026-10-03: the S7 409, recovery entry/exit and the LCD-passphrase AP; the rest is still bench-unverified. Landed 2026-10-05: GitHub-update WP9 (the repo setting, `d0bb22e4`, review fixes `5e6a26f4`); WP8, the board's TLS fetch, landed 2026-10-06 (`40f5635b`..`bc3bfde7`, host-tested and target-built, bench-untested), spare-relay WP-3..WP-6 and the MCP half of WP-7 (also: aux convert and the monitor-only freed zone, zones-page aux rows for every relay, a partial bench of the aux section 12, all in the On/off devices row), the backup-export float round-trip fix (`74056f6c`, `c0fefe16`), the `debug_reset(esp)` retry (`31da9bf6`), and a fresh bench soak that passed (`c39ab79c`), which cleared the cfg/NVS dual-write close; the close itself landed 2026-10-06 (row 65, bench soak owed). **Pending right now:**
> W5, the remaining recovery bench verification (threshold switch; the Pico upload waits on the debug probe), and
> everything hardware-gated in the index below. The completed plans
> `docs/CT_CHANNEL_MASK.md` and `docs/SCENARIO_SIMULATION.md` lost their `_PLAN`
> suffix 2026-10-02.

The system is two firmwares that must agree with each other:

- **`KilnFW`** — ESP32-S3 main controller. Thermocouples, SSR heater outputs, PID,
  profiles, Wi-Fi, web GUI. Partly built and partly verified on hardware.
- **`SaftyFW`** — RP2040 safety processor (A1). Independent overheat and fault
  detection, owns the mechanical pilot relay K4. **Built and running on real
  silicon**; every guard input is now produced, and what remains is
  commissioning values plus the hardware-gated trip proofs.

They talk over an isolated UART (a digital isolator, U6, as of 2026-08-25;
previously an optocoupler pair). That link, and the rule that **the safety
processor must be alive for the main processor to heat**, is what makes this one
project rather than two.

---

## Index of what is left, by complexity

Every open item in this file, in one table, so the size of the remaining work
is visible without reading 1000 lines. **This is an index, not a second copy of
the plan** — each row points at the milestone that owns the detail, and when
the two disagree the milestone is right. Complexity is effort *once the item is
unblocked*; an XL that is blocked on a decision is still one sentence of your
time away from being startable.

| Size | Means |
|---|---|
| **S** | An hour or less. One file, or one number, or one question answered |
| **M** | A session. Several files, or a bench procedure with a known script |
| **L** | Multiple sessions. Touches persisted data, or a subsystem, or needs its own test pass |
| **XL** | A project. New hardware in the loop, or an unretired risk with no reproducer yet |

### Blocked on you — nothing in the code can answer these

| Size | Item | Where |
|---|---|---|
Six of the nine questions from 2026-08-28 became work rather than questions —
see [M12](#m12--commissioning-the-operator-can-actually-do--opened-2026-08-28).
Eight more were decided by the owner on 2026-09-05. What is still genuinely
open is short:

| Size | Item | Where |
|---|---|---|
| S | **ESTOPWIRE (2027-01-01), host-tested only, not on the kiln.** No option to turn the emergency stop off: polarity fixed (HIGH = pressed), 0x0212 accepts only 0, confirmation needs the board to have seen the input pressed (`estop_seen`). Left: Pico and ESP images not flashed (kiln update needs a new OK); a kiln wired active-low now reads pressed and will not heat until rewired or given a wire; the unused stored debounce 0x0502 (the sampler uses the compile-time 50 ms) is a separate parameter that does nothing | `firmware/SaftyFW/docs/HARDWARE.md` 5.2 |
| S | **AUDIT5FIX test audit 5 findings** - built 2026-12-28, host-tested, not kiln-verified: a new Wi-Fi password is kept pending until a join succeeds (stored set kept otherwise), passwords of 1 to 7 characters refused, hidden networks by typing the name, scan answer never drops a name, trip cause and live-edit refusal follow the chosen unit, zero-length log records skipped and marked, cfg_convert refuses what it cannot express, LCD caption and pad fixes. Wi-Fi change keeps the working network by structure (AUDIT5FIX-R2): one attempt record names the credentials the driver accepted (the previous try is ended and its disconnect awaited before a change), every decision and the page note read it, events of an earlier attempt decide nothing, a password counts as refused at the third refusal in a row (about 10 to 45 s while the 60 s join window runs, about 3 min in AP fallback), saved networks that failed since they last worked are tried after the others (persisted in a separate NVS blob, written only on a proven link that changes it). Open: other prose (guard, autotune, config messages) stays Celsius, see KNOWN_ISSUES. | docs/KNOWN_ISSUES.md |
| S | **Kiln run logger, 2026-12-23.** Read-only PC-side logger for the owner's first all-zones autotune on the real kiln: polls GET endpoints only, writes `logs/kilnrun_<stamp>/` (raw poll, flat CSV, events, start and end snapshots) for later comparison with the host sims. Built and unit-tested against a fake server; the live dry run is the coordinator's. | `docs/KILN_RUN_LOGGER.md`, `tools/PcTools/src/kilnctrl/kiln_run_logger.py` |
| M | **ONEZONE: large one-zone kiln audit** - measured in sim, see docs/sim/ONEZONE_STUDY.md. Findings are open, no fix landed. Sub-rows ONEZONE-1 to ONEZONE-6. |
| M | **ONEZONE-1 weak/aged one-zone kiln faults by guard 1** - rule 1 BUILT (onezone1a): at the guard 1 trip a one-zone kiln ends finished short when a separate usable J7 agrees (ONEZONE_STUDY 9.13); host-simulated, not kiln-verified. Fix round done (dead element, stale sensor, false-low TC, stale placement refused; 120 of 120 dead-element rows fault). Kilns without a separate usable J7: ONEZONE-G1. Next packages: rule 2 (control on J7 after a thermocouple loss, ONEZONE-3) and rule 3 (false-low detection, ONEZONE-4); the J7 witness plumbing (thermo_j7_witness_usable, s_exec.j7w) is shared. | **ONEZONE-G1 built (host-simulated, `docs/sim/ONEZONE_G1_STUDY.md`):** plateau floor 8.0 for one zone and guard 1 heater-edge handling (give-back of one step, arrival allowance on edge pairs). Pending: kiln verification; cost: 4 ok3z1 cone 10 rows with 15 C steps end 0.3 cone colder.
| M | **G3NOISE guard 3 welded-relay false fault above 3 C of reading noise, no current sensor** - remedy A (180 s sliding span, first verdict held back on a coast) is built (docs/sim/G3NOISE_STUDY.md section 10): 0 false faults to 3.0 C p-p in the 5220-run grid (production: 130 of 360 one-zone and 76 of 120 3-zone at 2 C), real-weld detection on the study's weld rows +60 s / +2 C at 0.3 C noise and +180 s / +4 C at 2.0 C (a weld just above 1.0 C/min is slower, see KNOWN_ISSUES). Remains: 2 of 360 / 8 of 360 one-zone and 4 of 120 / 19 of 120 3-zone runs still false-fault at 3.5 / 4.0 C (the noise-aware threshold or estimator of the study, remedy C, would clear them); real kiln idle noise measured at 0.03 C rms (0.25 C p-p in 180 s), so the case is a margin, not an observed level; measure the noise while firing before building more. |
| M | **G3COAST guard 3 faults a healthy zone during its coast after heat-off, no neighbours and no current sensor** - found in review of G3NOISE (synthetic grid, old and new code alike): at 950 C 1167 of 4032 coast runs fault before G3NOISE and 1181 after (0.3 C noise), 2227 before and 1487 after at 1 C noise; a long tube lag (437 s) with a coast rise of 15 to 19 C faults in both. How likely these combinations are on a real kiln is unknown. Next: check it on the `ownerkiln` plant (sim_realexec rows with the zone heat-off coast and no neighbour duty) before building anything. G3EARLY (2026-12-27, `docs/sim/G3EARLY_STUDY.md` section 5) measured it on the owner plants without a sensor: size_90min_3z 24 of 24 rows trip guard 3 120 s after a heat-off (20 to 38 C of coast), ownerkiln3 cone 6 (150 C/h) 16 of 24 and bench gains 16 of 24 trip within 0.4 h; ownerkiln2, size_6h_3z and the large one-zone plant 0 of 24 each. **Studied 2026-12-27 (`docs/sim/G3COAST_STUDY.md`): no rule passes the gate (decay-on-margin prototype changed 0 of 432 / 72 / 120 / 144 healthy rows; any fixed allowance is more than 120 s later on 380 of 739 weld rows); nothing built. Open: owner decision (accept, or a sensor self-test pulse so every zone has a proof).** |
| H | **G1NOISE ownerkiln nom firing ends on guard 1 under reading noise** - found by the G3NOISE study (docs/sim/G3NOISE_STUDY.md section 10 and `docs/sim/data/g3noise/`): the ownerkiln nom 3-zone cone 6 firing with no current sensor ends on guard 1 (heating failed) in 2 of 20 runs at 2.0 C p-p reading noise and 12 to 19 of 20 runs from 3.0 C (guard 2 in a few more); does NOT reproduce on today's code (0 of 20 at 2 and 3 C; NOCTHOT landed), see docs/sim/G1NOISE_STUDY.md. Open parts: the one-zone autotune with 8 and 15 C heater steps still false-trips guard 1 in 4 of 6 draws (5-minute window, 0.4 to 0.8 C rise, trace the window), and a ceiling-limited one-zone kiln (cone 6) goes SHORT to FAULT with noise. A block-mean rule was built and rejected (no gain, 4 healthy rows worse); patch in `docs/sim/data/g1noise/`. |
| M | **G3WELD-NOCT guard 3 detects a real welded relay late or not at all without a current sensor** - existing gap, measured by the G3NOISE study (docs/sim/G3NOISE_STUDY.md section 5 and 10): with no current sensor guard 3 detects a stuck-on relay in only some rows (one-zone v0 at 300, 600, 1000 C; ownerkiln and one-zone v2 at 300 C) and on 3-zone plants only 6000 to 25000 s after the injection at about 1150 C true temperature; the peak-hold rows, one-zone v2 at 600 / 1000 C, 3-zone v2 and ownerkiln at 600 / 1000 C are not detected by guard 3 at all (the firing finishes or another guard ends it). Not a regression of G3NOISE-A. Next: decide what a no-sensor kiln may rely on (a heat-off rise test at the start of a firing, a tighter margin while the whole kiln is commanded off) and add it to the sim rows; the sensor path is the reliable detector. |
| S | **PICOUPD Pico update order and complete-transfer limit** - spare slot recorded STAGED before the first erase, rollback refused during a transfer, complete transfer without END aborts after 60 s. Host-model and source-scan tests only (update_task.c cannot be host-compiled); NOT verified on hardware. ESP main update checked: it already enters recovery before overwriting `app`, same order problem not present | None | `firmware/CommonFW/docs/UPDATE_PROTOCOL.md` |
| M | **ONEZONE-2 one-zone over-fire - NOT reproduced on the 2026-12-29 base (host simulation, `docs/sim/ONEZONE_OVER_STUDY.md`):** 475 healthy one-zone firings, 1 over +0.35 (small_1z cone 10 hold 10 power 1.1 +0.51: the hold floor of ARRGATE on a power-limited kiln at steep cone 10 kinetics, the arrival wait of 28 min then 450 s of floor), the ownerkiln high bracket now +0.20 (ARRGATE round 3, HOLDCAP). The one-zone ramp-end rule (the only zone as its own median) was built and measured: no row moved by more than 0.02 cone, not landed (`onezover_proto.patch.txt`). **HOLD60-COLD (2026-12-30, host sim, `docs/sim/HOLD60_STUDY.md`): the cold hold-60 end was the ramp-assist dwell credit (live top-up in the dwell, cap 50 percent, skips the 75 percent floor and the 0.98 end); no firing spends the credit any more: the peak hold ends by its heat work, every other hold is held in full; ownerkiln brackets cone 04 / 6 / 10 hold 30 to 180 now -0.03 to +0.22.** The dwell-credit code is deleted (CREDIT-DEL: autotune holds are open-ended or below the cone table, so nothing ever spent it). Open: the floor row above; one-zone `ok3_1z` at 1.05 to 1.25 power ends on guard 1 in 3 of 16 healthy rows (same without this change); kiln check. |
| M | **ONEZONE-3 TC open over 15 s faults one-zone run** - FIXED up to 360 s (30 s on the safety board's thermocouple; rule F, `docs/sim/TCGAP_STUDY.md`, and `docs/sim/TCDROP_STUDY.md`); a longer or permanent loss still ends the run. MEASURED in sim (9.6): controlling on J7 plus learned offset finishes all 12 rows (cone -0.5 to +0.1); nothing landed. |
| M | **ONEZONE-4 false-low TC step/slide undetected in one zone** - -30 C and slides over-fire +1.8 to +2.7 cone; Pico J7 only acts at 75 C. MEASURED in sim (9.7): one-sided deviation-from-history detector holds on J7, 24 of 38 fault rows better, 0 worse, 0 false alarms in 252 healthy; owner decision hold vs fault pending; nothing landed. |
| M | **ONEZONE-6 all-zones autotune on one big zone** - checkpoint stops on 22 of 60 runs, none complete at real-rate x3; start estimate 1.7-3 h short. |
| M | **TC sheath lag compensation (KilnFW per-zone), 2026-10-16.** Landed: `tc_sheath_tau_s` 0..600 s (default 0 = off, byte-identical), offset then lag lead, guards on the conservative of raw and compensated, wizard step 3 + zones page, zones v27 (D1 step, v1..v18 expired). Pico safety TC tau landed too (SET_PARAM 0x010B, S1/S2 conservative max, safety_cfg_store v8, wizard step 7 bare/tubed default 60 s). Pending: executor-tick negtest harness | `docs/TC_SHEATH_LAG_SIM.md` |
| M | **TC calibration run (sheath tau + offsets), owner request 2026-10-16.** Design landed: measure inside the STEP autotune (Pico vs zone TC cross-fit, opt-in hold tail) plus a standalone wizard step 10a; pyrometer optional; analytic retune from L_app - tau_s, no second autotune. Pending: owner answers to 5 questions, then `AUTOTUNE_METHOD_TC_CAL`, `tc_cal_estimate.c`, wizard/LCD screens, host-sim tests | `docs/TC_CALIBRATION_RUN_PLAN.md` |
| S | **LCD-A: skip-unchanged LVGL redraws, landed 2026-12-18 (`f625b6537`).** Pages no longer re-set unchanged labels, so LVGL invalidates and flushes less. Host-tested; not yet bench-measured against `display_flush_us`. | `firmware/KilnFW/docs/DRAM_PSRAM_STATUS.md` |
| S | **LCD-B: ESP32-S3 CPU 240 MHz, landed 2026-12-18 (`f625b6537`).** `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y` in `sdkconfig.defaults`. No 160 MHz baseline was taken before the kiln went to 240 MHz, so the soak checklist now uses absolute pass limits (die temperature, resets, flush stats). Pending: the soak on the kiln. | `firmware/KilnFW/docs/DRAM_PSRAM_STATUS.md` |
| S | **Open gaps after the 2026-12-20 thermocouple reading hold.** (1) A zone whose thermocouple is the Pico's J7 never rides through (`ridethru_try_enter` refuses it, `escalate_guard_trip` faults the run: the Pico's S5 would trip about 60 s after its own J7 dies, MED-1): the hold only moves that fault about 15 s later and removes it for dropouts under the allowance. Decide whether the J7 zone may ride through, and for how long, given S5's 60 s. (2) A one-zone kiln has no cross-check, so a fast false-low is not detected (guard 4 ends it at 600 s) and a dead thermocouple still faults the run after the hold. (3) A permanent false-low step of -50 C (under the threshold) is not detected at all (peak +3.2 cones in the sim). | `profile_executor_ridethru.c`, `profile_executor_relay_io.c` escalate_guard_trip, `docs/sim/TC_DROP_STUDY.md` |
| M | **KCFG-STALE: selective kiln-slot Pico-half refresh, landed 2026-12-18 (`be12c6763`).** After an operator-intent Pico commit the active slot's Pico half merges only the committed ids (plus changed derived params) on a posted flash-worker job, instead of a whole-table recapture that laundered unrelated divergence. Follow-up package FWSLOT (2026-12-18): witness flush gets its own post slot (H1), pending ids are skipped by the divergence evaluation and the refresh is serviced on the next poll tick (L1), a merge whose hash cannot be recomputed fails the save (L2), 5 failed saves or a quarantined store drop the refresh (L3), the httpd slot save runs on the flash worker (L4), LVGL never vTaskDelay(0) (L5), absolute soak limits (L6). Host-tested; target-built, not flashed. | `firmware/KilnFW/App/drivers/persist/kiln_cfg_store.c` |
| — | **LittleFS `cfg` partition** (owner-directed migration, 2026-09-07): mounted on the bench board, NVS still authoritative (it was reformatted to 0 files 2026-09-30, `docs/BENCH_TEST_LOG.md`; that format did cover the profile-slot reformat: `GET /api/cfgfs` read the full 2,424,832 B geometry with 8 files on 2026-10-03); the RP2040 `config_store` A/B sectors and their seqlock fix are flashed. Dual-write window closed in code 2026-10-06 (owner decision 2026-10-05; evidence in `docs/CONFIG_FILESYSTEM.md`: 20 clean boots, one file-backed firing, one backup round trip): config saves now go to the cfg file only and NVS stays a read-only legacy source migrated lazily; with cfg unmounted saves are refused (503) and readiness/LCD prompt the format (owner decision 2026-10-06). Opus-reviewed and landed on origin/main 2026-10-06 (`af6e12eb`, `677af06a`, `87488d77`, `2c04a8eb`, plus the review-fix commits `9cd3cbd8` and `d5e8d3bd`: a profile delete no longer copies the in-RAM rev array and bitmap into NVS, which reverted other post-close edits and deleted file-only slots at the next boot; recovery mode no longer advises a format and `POST /api/cfgfs/format_confirm` answers 409 there), host-tested and target-built, not flashed; the iter_tune store was closed the same way and the profile favorites, live-edit record and working profile, CT verdict and setup-wizard progress moved from NVS to cfg files on 2026-10-07 (owner decision; read fallback and first-boot migration kept, saves refused when unmounted, host-tested, not flashed); the post-close bench soak ran 2026-10-08 on `d05d2411` (5 reboots, a firing, export round trip, profile delete across a reboot, all PASS) and found one bug: a profile re-saved into a slot deleted in an EARLIER boot was lost at the next boot (stale NVS rev counter beat the new file rev); fixed in `profiles_http.c` (an unused slot keeps its NVS rev as the save floor) with a host test, negative-tested, reflashed and verified on the bench 2026-10-09 (`docs/BENCH_TEST_LOG.md`, `docs/CONFIG_FILESYSTEM.md` "NVS dual-write close"); relay names, TZ and the hidden-builtin mask are dual-written too (`288dc91c`, `2749be53`, zone normals `208de3d4`); a kiln-scope factory reset now also deletes its 11 kiln_nvs mirror files (`22027692`), and a profiles-scope reset sweeps the `profiles/prof<N>.json` slot mirrors and `stats/fs<N>.dat` firing-history mirrors (`2a94ae43`, `b1e3f3e6`), and `GET /api/cfgfs` now carries `zone_normals` and `relay_names` rows, 13 in all, with an honest 13-row worst-case sizing test and a 4096 B heap scratch (`d74e67cd`, `b1b5b2bf`, `e3e16ffc`); all of this is on the bench board since the 2026-10-04 reflash to `e3e16ffc`, and the earlier items since the 2026-10-04 reflash to `419e426b`, where `zone_normals.dat` appeared in `/api/cfgfs` on first boot (the reset paths and the banner are not bench-verified); follow-on commits of 2026-10-04, all of today's items are on the bench board since the 2026-10-04 reflash to `2eb0e431`: `ca44e060` (quiet read-only status accessors, `pref_cfg_fs_load_raw_quiet()` and `relay_names_decode_any_impl(quiet)`, so `GET /api/cfgfs` polling no longer logs wrong-size/REJECTED warnings), `f28b5aff`/`2eb0e431` (relay_cycles false `diverged:true` at equal revs traced to uninitialised struct padding in `relay_cycles_init()`'s NVS candidate; candidates are now zeroed and the relay_cycles and adaptive_tune ki-baseline status accessors compare data fields, never padding; a file written by the old init carries garbage padding, so the first boot of the fixed firmware logs one more "DIVERGED, adopting NVS" and rewrites it, after which it stays in sync; bench-verified on the 2026-10-04 reflash to `2eb0e431`: all 13 rows `diverged:false` on the first read, `docs/BENCH_TEST_LOG.md`), `4bcc4b0e` (`cfg_fs.c` `sweep_tmp()` path buffers moved to heap scratch, fixing a 16 B `check_system_uart_bridge_stack_budget.ps1` overshoot on origin/main; deepest path now 1648 B of the 1936 B ceiling) and `7570ac19` (`flash_worker_lint.py` `CFG_FS_ALLOWLIST` entries for the three factory-reset scope-sweep `cfg_fs_delete` sites, which had been failing the standing suite since 22027692/2a94ae43); `9310367b` (the `GET /api/cfgfs` status path's transient scratch moved to PSRAM via `persist_scratch_alloc()`; one GET no longer moves the internal heap low-water mark, 16519 B before and after on the bench, which now runs `9310367b` since the 2026-10-04 reflash); the ask-first refusal banner is wired into the LCD home strip, `/api/status` and the web dashboard (informational; confirm stays on Settings; host-tested only, not bench-verified). Open nits: the diagnostics page polls `/api/cfgfs` every 10 s (decision pending whether to slow it). `check_persist_scratch_malloc_caps.ps1` now covers the status-path files (`79a069bb`) and `kiln_cfg_store_cfg_fs.c`/`zones_config_cfg_fs.c` (their file buffers moved to `persist_scratch_alloc()`). History: `docs/COMPLETED_2026-10.md`, `docs/CONFIG_FILESYSTEM.md`. | `docs/CONFIG_FILESYSTEM.md` |
| — | **On/off device zones — owner request 2026-09-07, decisions settled 2026-09-14.** A zone may drive a non-heater on/off device (vent, damper, fan, water feed) instead of a heating element, switched by per-segment rules on ramp phase / direction / temperature / time, with a stalled ramp counting as a dwell. **Not "design only" — steps 1-8 of the 9-step plan are shipped and host-tested** (`d58492c9`, `3d740f78`, `dd1d6ada`, `172e3081`/`b46c120c`, `bf1db47f`, `83c8b28b`/`e8e32c7a`, `be27d461`); this row previously understated remaining work by ~8 steps. Safety core: guards 1/2/3/4/9 disabled for such a zone, per zone (`docs/ON_OFF_ZONE_PLAN.md` sec 1's guard table) — guard 1 (HEATING_FAILED) would otherwise false-trip on a *correctly working* vent, since "duty high, temperature flat" is both its trip condition and the device's normal signature. **2026-09-14: owner asked to decouple an on/off device from the 3-slot heating-zone array so it binds a spare relay instead — investigated and found genuinely large** (the zone array is hard-sized at `MAX31856_CHANNEL_COUNT` = 3 everywhere: guards, coupling matrix, firing records, persisted `zone_cfg_t`, HTTP surface; widening it needs a `ZONES_CFG_VERSION` schema bump, a frozen prior struct, a converter and a CRC check — `docs/audits/on_off_spare_relay_binding_2026-09-14.md`); **not implemented at that time, per D1 of `docs/audits/on_off_zone_decisions_2026-09-14.md` -- D1 is OVERTURNED by the owner requirement below (2026-10-04); see `docs/SPARE_RELAY_ONOFF_PLAN.md`**. Two engineering gaps from that decisions doc closed 2026-09-14: `adaptive_tune`/`firing_score`'s firing-stats snapshot now skip on/off zones as training data (`adaptive_tune.c`, `profile_executor_firing_stats.c`), and `docs/SAFETY_CASE.md` now carries the guard-3 coverage gap and the `max_temp_c == 0` relaxation. **Remaining open item: step 9, a supervised bench session with dry contacts — no on/off zone has ever actuated a physical relay.** **2026-09-20: step 5b added** — `profiles_page.html` previously had no editor for a profile's on/off rules at all (it only echoed `on_off_rules` back unchanged on save); an "On/off devices" section now lets an operator add/edit/remove per-segment rules from the browser, wired into save/load/preview, plus a real fixed gap (`rule%u_temp_source` was never sent, so any saved temperature condition was silently inert). **Follow-up 2026-09-20:** fixed a silent rule-destruction defect in that same editor -- a stale/absent zone used to serialize as an empty value and get silently dropped on save; it now round-trips via a flagged orphan option and save is refused client-side while any row is stale, plus a widened JSON byte budget and a new `check_page_js_tests.ps1` standing check; `4fe0a38d` then closed the Opus review nits on that pass (bounded temp_c import, stderr-safe check wrapper). **Owner requirement 2026-10-04 (overturns the 2026-09-14 D1 rejection above):** "we have 4 relays, the 4th was always intended for this and the ones not assigned to a zone where always intended to be used for things like this". Spare (unassigned) relays must be bindable to on/off devices without consuming a heating-zone slot. The plan has landed (`docs/SPARE_RELAY_ONOFF_PLAN.md`) and the owner's open questions are decided (2026-10-04, its section 14, including a v1 manual aux toggle); spare-relay binding is not yet usable end to end. WP-0 (verify premises) done (findings in plan sec 15, bfc4a455); WP-1 (`aux_outputs_cfg` store) landed 2026-10-04 (`1f70c419`); WP-2 landed (`622f0539`: ADMIN `/api/aux_outputs` config and `/api/aux_outputs/manual` routes, manual idle-only 409, aux-conflict 409 in zones POST and backup import, `max_uri_handlers` 170 to 175); WP-9 landed (`bc21b218`: ESP strips aux-bound relay bits from the Pico relay mask). WP-4 landed (`5dcf89f3`: profile rule targets for aux, validated on every entry point); WP-5 landed 2026-10-05 (zones aux editor, aux rule targets, dashboard manual toggle; browser/bench check still owed); WP-3 (executor) landed (host-tested only, no board run; follow-ups landed on origin/main 2026-10-07 after an Opus re-review, `98f6fb86`, `97160f63`, `12e426c8`, `ee696752`, `e9eb2303`, `6c832bb3`: shared input builder, dead-sensor fail-safe, on/off zones off the run-start baseline and warm-start pick, min_off not applied before the first ON, min_off_s seeded from a RAM-only last-OFF time per relay, that tracker's state guarded by a critical section); WP-6 landed (2026-10-05: aux state in /api/status, LCD home rail captions); WP-7 landed (MCP half `control_get_aux_outputs`/`control_set_aux_output`/`control_set_aux_manual` in `d6559fac`; backup half 2026-10-06: `aux_outputs` in backup export/import, an absent key preserves); WP-8 docs half landed 2026-10-06 (bench session still pending). Zones page aux rows now cover every relay the firmware accepts (1-4), including spares past relay_count (host-checked only; firmware and LCD were already relay_count-independent). Convert of an existing ON_OFF zone to an aux output landed 2026-10-06 (`move_zone_to_aux` on POST /api/zones, MCP `control_convert_onoff_zone_to_aux`; host-tested only). The freed zone is monitor-only per the owner decision of 2026-10-05, now in code through `zone_is_monitor_only()`: no PID, ramp lock, guard-9 start check or lag/heat-rise guards; guards 5/6/7 stay; its coupling row and column are masked (`docs/SPARE_RELAY_ONOFF_PLAN.md` sec 10). Its per-tick executor wiring is host-tested through the real executor tick (`test_monitor_only_zone_tick_wiring()`, negative-tested). The run-start temperature baseline and the warm-start coolest-zone pick skip monitor-only zones (`profile_executor_baseline_zone()`, `profile_executor_run.c`; a mask with only monitor-only zones is refused at start with a message naming monitor-only; host-tested, negative-tested). Reviewed and left as is on purpose: the per-zone approach-rate cap and resume bumpless-seed loops still visit a monitor-only zone (their values feed only PID and guards the zone is exempt from), and the start-time "segment target above zone max_temp_c" and missing-ceiling refusals still check it (guard 5 stays active for it, so refusing a target above its ceiling fails closed). S3 blind spot decided 2026-10-04: aux outside the CT, ESP strips aux bits from the Pico masks (WP-9). **Bench 2026-10-06 (partial, `docs/BENCH_TEST_LOG.md`):** aux config and manual on/off on relay 4 verified by relay shadow/io_read with the safety link up; the rule-driven firing steps (sec 12 steps 3, 4, 6, 7) and the convert route are still unrun (no profile with an aux rule was authored; firmware 9662c3fe has no `move_zone_to_aux`). **Bench 2026-10-09 (`docs/BENCH_TEST_LOG.md`):** after the case fixes the aux suite cases AX-C01, AX-C02, AX-T01 and AX-K01 all PASS (rule-driven aux firing ran and ended cleanly); the convert route and the external supply wiring are still unverified. | `docs/ON_OFF_ZONE_PLAN.md`, `docs/SPARE_RELAY_ONOFF_PLAN.md` | failsafe_on_pause per-output override removed 2026-10-08 as dead (never produced); re-add with a zone_cfg field + persistence + UI if wanted
| S | S8 sanity rate — tool added `c49bb0e9`: `safety_set_rate_guard()`/`safety_get_rate_guard()` now expose config_store 0x0204/0x0205 over `POST`/`GET /api/safety/commissioning` (mirrors `safety_set_ct_cal`'s confirm-gated, read-back-verified pattern; refuses off `confirm`, a running firing/autotune, or an ARMED relay). **Corrected 2026-09-14 roadmap truth-up: this row said the guard "remains DORMANT (0)" — live `safety_get_rate_guard()` then read `max_rate_c_per_min=20 (ARMED)`, `rate_window_s=60`, a hand-set bench value.** **Corrected 2026-10-04: that 20 C/min is stale.** A live `safety_get_rate_guard()` read on 2026-10-04 (firmware `9310367b`, Pico `405d3c54`) returned "S8 max_rate_c_per_min=33.3C/min (ARMED) | rate_window_s=60", matching `docs/BENCH_TEST_LOG.md:47` and the compiled default (`firmware/SaftyFW/src/config_store.h:216`). **Decided 2026-10-04:** the owner keeps 33.3 C/min for now and will commission a tighter measured value after the first real-kiln firings (input: `docs/audits/s8_rate_guard_nuisance_trip_2026-10-04.md`). | M3 |
| **S** | **Display items needing the owner's own hands/eyes, 2026-09-04.** Three separate (touch corner accuracy CLOSED `f028e2f` — see M1): (1) a residual blue tint on the ST7796 panel with every firmware cause eliminated by measurement — needs the owner's eye, or a colorimeter, or a second unit; (2) wake-on-touch, first-touch-swallow and error-dismissal behaviour on display power, which need a finger on the actual glass; (3) the STOP-block 5V I2C hazard measurement at meter-module pins 10/12, still not taken. | `DISPLAY_ST7796_PLAN.md` §4 |
| — | **Guard evidence is mostly host-tested, not hardware-verified.** Of ~20 tracked guard-level claims, 19 are host-tested and only **3** are hardware-verified (**corrected 2026-09-15 roadmap claim audit** — the three rows are S5's *hardware fit*, S5's *masking-before-fit* finding, and KilnFW thermal_guard guard 6. The E-stop polarity fix was named here as the third and is **not** one: `SAFETY_CASE.md` §4 classes S7 as host-tested and negative-tested. The count was right, the attribution was wrong, and it credited the E-stop path with evidence it does not have) — everything else, including all of S1–S4/S6–S14's trip logic and KilnFW guards 1/2/3/4/5/7/9, has never been provoked on real silicon | `docs/SAFETY_CASE.md` §4 rollup; `GUARD_TEST_MATRIX.md` §3 |

**Current owner-dependent items, 2026-09-09 sweep** (nothing in the code can close these; listed together so they don't have to be re-derived per session):

| Item | Blocks | Where |
|---|---|---|
| Bench webcam re-aim + LCD colour verification (numeric pixel sampling, not eyeball) | Display power / colour items above | `CLAUDE.md` "Camera aim (2026-09-06)"; `DISPLAY_ST7796_PLAN.md` §4 |
| `abs_max_temp_c` must be raised **Pico-first, then ESP**, before a real (non-bench) firing — and the Pico's ceiling must never end up tighter than the ESP's | Real-kiln firing readiness | `docs/SETUP_WIZARD.md`; `docs/ON_OFF_ZONE_PLAN.md` |
| S8 is ARMED at 33.3 °C/min on the bench (read back 2026-10-04; the earlier hand-set 20 is gone, see the M3 row above) — whether 33.3 is right for a real kiln, or a tighter measured value should be commissioned, is **decided 2026-10-04**: keep 33.3 for now, commission a tighter measured value after the first real-kiln firings | S8 (rate-of-rise) real-world accuracy | M3 row above; `firmware/SaftyFW/docs/GUARD_TEST_MATRIX.md` |
| Main-tree fast-forward (2026-10-03): `docs/BENCH_TEST_LOG.md` carries foreign staged and unstaged edits (`MM`) in the shared tree, so the tree sits at `410c346c`. The kilnctrl MCP server imports from that tree, so no PcTools change landed since then is live on the bench | Every bench run through the runner that needs newer PcTools code; the server restart after the `mcp_server_core` split | `CLAUDE.md` "Stale-server self-announcing" |
| Landed 2026-10-05 (cherry-picked from `C:\wt\migcheck_f3idn3` onto origin/main): `tools/check_config_migration_steps.ps1` chain-integrity rules for kiln slots, profiles and the RP2040 store, 40/40 tests, PASS on real sources, negative-tested by hand. Nothing left to push; the old worktree can be removed by its owner | None | `docs/CONFIG_MIGRATION_CHAIN.md` |
| Landed 2026-10-08 (tooling and checks, all on origin/main): build gate now machine-wide with 8 heavy + 8 light slots, FIFO tickets, holder records, max-hold (`d1c700b5`, `664067b7`, earlier `5d9429e1`); `tools/land.ps1` and `agent_tail.ps1` fixes (`10cb46af`); KilnFW and SaftyFW host-test parallel compile pools (`62fc73a8`, `613a9b72`); `check_negtest` parallel case groups, 751 s to about 170 s (`d4f52d79`); shared pinned ccache for the `check_00` KilnFW target builds (`feac39ee`); known-failures-on-main baseline `tools/main_baseline.ps1` (`522c492e`, `7c3818a1`, `d05d2411`); `check_system_mode_gate_call_sites` (`9c1ac07f`, `SYSTEM_MODE_GATE` 3.6 slice 6); `check_config_migration_steps` D1 new-step-per-bump, fixture-referenced and D2 floor rules for all stores (`09d4f392`, `CONFIG_MIGRATION_CHAIN` 5.1). Release signing (WP11) removal finished (`a1d242b7`, `d06eeabb`): the stager accepts an image only when `project_name` is exactly `KilnCtrl` (`update_stage.c`). Nothing pending from these | None | `docs/agent_rules/COMMON.md`; `docs/SYSTEM_MODE_GATE.md`; `docs/CONFIG_MIGRATION_CHAIN.md` |
| Landed 2026-10-09 on origin/dev (not yet promoted to main; host-tested only, no board run): dev/main flow -- agents push to `origin/dev` with `tools/land.ps1` (default `-Target dev`), the coordinator runs the full suite on the dev tip and squash-promotes into main with `tools/dev_promote.ps1` (`9a3e7c84`, `c07b3132`, `bea8238f`; rules in `docs/agent_rules/COMMON.md`); profile revision floor seeded from persisted revs on the files-only path, saves refused while the floor is unknown, firing-stats erase NVS-first (`887c5a96`, `f8c641bd`); zones config OOM paths cannot-decide and keep the rev floor (`415bd942`); backup import runs the real profile validators in pass 1 and commits zones/aux before profiles (`ef6ccdd0`); stage upload erases the header sector only after identity/version/policy checks (`4c1aebf1`); `build_kilnfw` progress-based stall timeout (`007e2ad6`); persist scratch via `persist_scratch_alloc` (`ee2d0724`); aux bench-suite case fixes (`0b25b1f8`, `8b8617f2`, `7ca6d41e`). Nothing pending from these beyond promotion to main | None | `docs/agent_rules/COMMON.md`; `docs/GITHUB_RELEASE_UPDATE_PLAN.md` |
| Landed 2026-10-09 on origin/dev, second batch (not yet promoted; host/fake-board tests only, nothing run on hardware): bench_test judges and cases -- OT-B02 suite summary (`d3e2a6ba`), ST-01..04 (`fe39e090`), SP-10 (INCONCLUSIVE by design) and SP-11 (`acc9944a`), LCD-05 brightness, LCD-06 blank timeout, LCD-13 segments paging (`ba9bbcc3`, `80da71d6`); judge-less registry ratchet with a new-case-id test (`4d9ccd04`, allowlist entries dropped in `104a0055`, `b7a0648d`); `release_gates.py bench-evidence` subcommand for the bench-pass-7d gate, wired in `main()` with an end-to-end CLI test (`215ef8e2`, `4be2ab67`); four remaining gate negative-test evidence rows audited by real mutation runs (`64d961de`). Route tier review LOW-3: `recovery_mode` now served by `/api/status` and `/api/ota/esp/status` is ADMIN; LOW-5 (legacy OTA routes) kept by owner decision (`46616a4e`). Aux outputs: per-run `on_time_s`/`switch_count` in `/api/profile_exec` (`70659b5d`), safety review `docs/audits/AUX_OUTPUTS_SAFETY_REVIEW_2026-10-09.md` (`7af97779`). Pico-reboot-mid-firing injection script, E2 judged on the link-fault line, fake-board tests only -- **not hardware-verified** (`5e26edea`, `8b69f0b9`). Offline PWM-ripple sensor-tau estimator `iter_tune_ripple`, diagnostic only, refuses gate-set captures, no gain estimate (`NEEDS_GAIN` without `--gain-c`) (`cacd63ce`, `375476ed`); it still needs a dedicated capture before it can close the dwell-peak bar. Nothing pending beyond promotion to main | None | `docs/BENCH_TEST_SYSTEM_PLAN.md`; `docs/ITER_TUNE_REDESIGN.md`; `docs/WEB_AUTH_PLAN.md` |
| Landed 2026-10-09 on origin/dev, third batch (not yet promoted to main; host/fake-board tests only, nothing run on hardware): bench-test WEB judges for the 93 judge-less WEB-* cases (`docs/BENCH_TEST_WEB_JUDGES_PLAN.md`): harness prerequisites (`d44a3b4c`), DASH-02..12 (`424f4129`), PROF/STIM/ZONE (`1c9d6bb7`), SAF/COMM/RDY/WIZ/SET/DISP (`6d6d04e5`), DIAG/OTA/WIFI/SEC/BAK/KCFG/LOG/X (`139471ff`), run-start probe hook for WIFI-05/SEC-06 (`8340e540`). Aux safety review findings F1-F4 fixed: aux dropped on any safety fault while paused or idle (`1a516706`), RAM committed only after a successful save and the store locked (`2ae8d1e6`), `docs/audits/AUX_OUTPUTS_SAFETY_REVIEW_2026-10-09.md`. Update chain: review fixes (`b5bcdb73`), `release_gates` bench-evidence requires the full suite and per-case verdicts (`7d8722f8`) and is wired into `make_release` (`9e664dfb`), `docs/GITHUB_RELEASE_UPDATE_PLAN.md`. CSRF: cross-origin state-changing requests refused (`fd196627`, recovery mirror `6ea993ce`). Backup coverage: unit, ramp_assist, display_power, hidden profiles, tz, relay_names (`ae4fde7f`), relay_cycles wear counters (`290db19e`), hidden-builtin mask sized to 32 bits (`d56fa877`). Dev reviews: `docs/audits/DEV_FIRMWARE_REVIEW_2_2026-10-09.md` and `DEV_FIRMWARE_REVIEW_3_2026-10-09.md` fixes (`70ec462c`, `4c8ecc4f`, `1a516706`, `d56fa877`, `45c2b4de`), dev tools review LOW-1/3/4 (`c231c97c`). Pending: promotion to main via `tools/dev_promote.ps1`; a bench run of the WEB judges and the new CSRF check | None | `docs/BENCH_TEST_WEB_JUDGES_PLAN.md`; `docs/GITHUB_RELEASE_UPDATE_PLAN.md`; `docs/SPARE_RELAY_ONOFF_PLAN.md` |
| Landed 2026-10-09 on origin/dev, fourth batch (not yet promoted to main; host/fake-board tests only, nothing run on hardware): strict form parsing (NUL refused, end-pointer/range checks, present-but-blank optional zone fields; `e7c98209`, `6ce51540`, `953903c9`) and caller fixes: wizard step 11 full set_policy, blank autotune duty, none-comparison rule (`2086e1de`), explicit builtin id = copy-to-first-free (`3ade435b`), zones blank guard/xzone = 0 and blank pc_link keeps stored value (`aba69118`), long setup note truncates UTF-8-safe, reset body cap 512 on heap (`b744de75`), wizard test follows shortened note (`762a1f2a`). Factory-reset writer fence: cfg save-lock barrier and per-writer refusals (`b1020e56`, `63b808e8`, `c2aa85e0`). Profile slot generation seqlock around every RAM assign (`6f154560`, tests `dd46bc6d`, `cdc44d2e`); start refuses a slot deleted and re-saved after the copy (`5c046ea1`). Kilnlink v17: boot_id from pico_rand (`bcc75d61`), reboot forgets cached DIAG trip_seq and link-down invalidates the uptime baseline (`b475e7d7`, `cb4ffda7`), peer version reset on boot_id change and its review fixes (`8838dea7`, `fe5ac57f`). Host header allow-list (`697d1027`), board hostname first label accepted and absolute captive 302 (`2d1f637d`). Stack analyser: LongCallTracker keeps the l32r union and taints on non-l32r writes, executor/httpd ceilings re-baselined (`c094c089`). kiln cfg swap: distinct `rollback_active_id_unsaved` fault (`65276a7b`, `7f10efe3`). Reviews: `docs/audits/DEV_RSTFENCE_OTAFIX_REVIEW_2026-10-09.md` (`103b7649`), `DEV_LINKCOV_PROFSEQ_REVIEW_2026-10-09.md` (`87c6f1f9`), `SAFTYFW_8838DEA7_REVIEW_2026-10-09.md` (`75c9529f`, `278b99be`), `DEV_REVIEW_9_2026-10-09.md` and `DEV_REVIEW_10_2026-10-09.md`. Open review findings: rstfence MED-1 and MED-2; httpd stack headroom; Pico call-site test (8838dea7 review LOW-A); Host suffix rebinding; linkcov MED-1. Pending: promotion to main via `tools/dev_promote.ps1` | None | `docs/audits/DEV_RSTFENCE_OTAFIX_REVIEW_2026-10-09.md`; `docs/audits/DEV_LINKCOV_PROFSEQ_REVIEW_2026-10-09.md`; `docs/audits/SAFTYFW_8838DEA7_REVIEW_2026-10-09.md` |
| Landed 2026-10-09 on origin/dev, fourth batch (not yet promoted to main; host/fake-board tests only, nothing run on hardware): bench_test judges LCD-07 rail pills, LCD-15 network page, LCD-17 touch-cal back-out, LCD-18 topbar warning tier (read-only, `91191a59`); board-writing judges LCD-10 start/stop confirm, LCD-11 two-tap delete, LCD-12 builder save (`a7be7ba6`); OT-E11 recovery image receives an app image and LCD-20 (`3a593a7c`); review of the writing judges `docs/audits/BENCH_WRITING_JUDGES_REVIEW_2026-10-09.md` (`b30208c0`). WEB judge fixes: authed GET sends `Accept-Encoding: gzip` and decodes (fixed 17 406 FAILs, `3164aab2`); ZONE-03/DIAG-02/OTA-03,04/WIFI-03/BAK-04/SEC-06 fixes, `/api/thermo/faults` stale uses the age threshold (`6076535a`); fail-closed write gate for every WEB writing judge (`8b193746`, `9e2ac9ef`, `df75de64`). Firmware: save mutexes for profiles (`0880162b` .. `fb236ec4`, convert-busy refusal answers 409) and zones config (`ea345348`), save lock for `unit_pref`/`profiles_favorites` (`b952c302`); profile prev-rev tail preserved, junk repair fails closed (`512cb4e3`, `523ba6dc`); wifi_prov legacy-credential adoption one-shot (`7551d44a`, `ba714c93`); aux fault-drop covers every non-zone relay (`8c287553`), aux review F5-F7 (`8073e66f`); update chain review 5/7 fixes (`dcd67f54`, `2841144c`); CSRF header glue (`8a4739e6`); backup import oversized catalogue refused in pass 1 (`9155d194`). Reviews 4-9: `docs/audits/DEV_FIRMWARE_REVIEW_4_2026-10-09.md` .. `DEV_FIRMWARE_REVIEW_8_2026-10-09.md`, `DEV_REVIEW_9_2026-10-09.md` (`a7433500`). Pending: promotion to main via `tools/dev_promote.ps1`; a bench run of the new LCD and WEB judges | None | `docs/BENCH_TEST_SYSTEM_PLAN.md`; `docs/BENCH_TEST_WEB_JUDGES_PLAN.md`; `docs/GITHUB_RELEASE_UPDATE_PLAN.md` |
| Landed 2026-10-09 on origin/dev, fifth batch (not yet promoted to main; host/fake-board tests only, nothing run on hardware): Safety link: Pico ANNOUNCE state grouped in `link_peer_announce_t` (`e6a0ff34`), bounded DIAG-driven ESP re-announce (`e0a038d6`), Pico boot_id change logged once (`2b9b8e73`). Profiles/persist: refuse starts until boot load done and bracket boot-load writes (`7452e63b`), legacy NVS blob retired when the higher-rev cfg file is adopted (`65ac0650`), rejected zones.json kept as zones.json.bad with a latched load fault (`ab210508`), kept rollback journal refuses zones save and reset check precedes RAM change (`462eb838`), swap fault buffer 32 B (`937af9cc`), Accept vs adaptive run-end apply and heat-claim re-check in zones setters (`4e3282fb`, `b813b027`), heap scratch for status_get and POST /api/zones (`a69ff8fb`), backup import refuses zone entries for absent zones in pass 1 (`f1cb3604`). Web/auth: Host allow-list narrowed to bare name, .local and fixed LAN suffixes (`f8dffd8d`), captive 302 absolute URL only for AP-arrived requests (`5e03dbc0`), host-refusal guidance and wizard save-failure reporting (`0aec8e7c`), web-fix review fixes (`753f40f6`), TOTP forgot/reset handler fixes (`f8860c92`), web-auth tables, touch groups and wifi scan buffers moved to PSRAM (`e76e582b`). Update chain: fetch heap precheck 29556 B so an idle board is admitted (`f354981b`). Tooling: PcTools review fixes (`c23ebb76`), backup-first on every factory reset path plus per-call MCP audit log (`bc334d45`), httpd start-path stack 5248 -> 4496 B with lowered ceiling baseline (`3b3b9dce`), aux-conflict check follows `zones_post_apply_body` (`696e981f`), OTA page inline script comment fix and recovery page lint (`2c0ca043`), admin-auth bench test scripted (`2ca124f5`). Audits/reviews: dev firmware reviews 9-11 (`18d50c10`, `19745076`, `ca6eb058`), host allow-list and linkcov LOWs review (`a58edbd6`), hostfix review (`79b6a501`, `8283a0cd`), PSRAM moves and TOTP review (`3ef3285b`), stack analyser review (`8e44b431`), Pico announce review (`57c44221`), internal heap margin research (`ac6bed8b`), DRAM growth attribution (`336799e7`), bench PROF1 DIVERGED investigation (`289ea39c`), KILN_NVS loss traced to host UART factory reset (`05d4ea58`, tooling recommendations 1-3 done `922578ac`). Open: bench re-run of the new judges, E-stop interlock blocks the bench rerun; Pending: promotion to main via `tools/dev_promote.ps1` | None | `docs/audits/DEV_FIRMWARE_REVIEW_11_2026-10-09.md` |
| Landed 2026-10-10 on origin/dev (not yet promoted; host tests only, nothing run on hardware): safety-link fix batch 2 -- fatal-cause Pico reboot holds the firing paused with K4 open and a visible `pause_reason`, unconfirmed grant pauses, per-episode K4 state, `profile_exec_wdt` stack 6144, SaftyFW trip snapshot seqlock, DIAG persist wait 5 s; owner decision open on benign reboots; see `docs/audits/REVIEW_SAFETY_LINK_FIX_2026-10-10.md` |
| Landed 2026-10-10 on origin/dev, record of the 136 non-merge commits since `9121e2b9d` (not yet promoted; host and fake-board tests only, nothing run on hardware). Safety link: sl3 batch (slow bounded re-announce, undecided reboot status, estop clear fails closed; `51df2ccc1`, `6b3534e55`, `35d6fda6a`); LD-01/LD-02 start gates require the link up (`804f67e85`, `6b41e51ca`, `06eb0b62c`); estop heat-only gate (`24a5f6116`, `378d76eab`); SaftyFW trip path review (`c1f84de1b`) | None | `docs/audits/REVIEW_SAFETY_LINK_FIX2_2026-10-10.md`, `docs/audits/REVIEW_FIRING_FIX2_2026-10-10.md` |
| Landed 2026-10-10 on origin/dev, firing path (same record, not promoted): firing fix batch 3 keeps pending zone OFF across run start and retries unowned bits (`3c57e1d54`); guard 9 pending verdict carried to FAULTED, APP source before relay cut (`1fe83614a`); profile_executor relay OFF results captured (`0248c33fe`); adaptive_tune revert verified by re-read (`f2e9f35a1`); autotune accept refused-not-written state (`3408a12ad`); live-profile working-copy generation (`b908598ca`); profile saves refused before boot load (`c83c63584`) | None | `docs/audits/REVIEW_FIRING_FIX2_2026-10-10.md` |
| Landed 2026-10-10 on origin/dev, persistence (same record, not promoted): zones POST refused while undecided, visible degraded stores with 409 (`8a8b35e7a`); unreadable cfg file keeps NVS copy (`a433b9637`); over-size zones.json is cannot-decide, never absent (`138975bee`); kiln_cfg boot restore keeps active id (`f7d4b08fb`); crash_report v3 migration (`ea14c8fbd`); backup/zones/safety_link topology scoped to owning task (`f5c91ecde`); backup_import scratch via persist_scratch_alloc (`0a03e8b01`); cfg_fs_mount format doc (`4bd1de732`) | None | `docs/audits/REVIEW_PERSFX_2026-10-10.md` |
| Landed 2026-10-10 on origin/dev, web and Wi-Fi (same record, not promoted): settings/backup/live-profile fixes D1-D7 (`8711ebf7d`); unsaved-changes beforeunload guard (`392da5b7f`); editSeq guards on settings pages (`4fac4ad91`); Wi-Fi/web review fixes F1-F6, F8 (`2cd02753c`); executing vm tests for web pages (`d26d2e4b1`, `496c71ccf`) | None | `docs/audits/` web review entries 2026-10-10 (`5e4a61c81`, `1d9ca59ce`) |
| Landed 2026-10-10 on origin/dev, host tests (same record, not promoted): round 2 campaigns R2-A..F (`51ab1ea36`, `a3950b140`, `68548bef8`, `2e515d27e`, `0131bb43a`, `f5e7a6002`), R2-1/R2-9/R2-10 (`31779fc9f`, `2a5f1d60c`, `508b30f44`, `b9a659737`, `5a3cd917f`); campaigns 2 and 8 and 10 (`a23a67daa`, `251f9b2e3`, `bbb25f5de`); LCD profile-builder seams (`21b163662`); the round-2 gap list is `1d5c5d683` | None | `docs/HOST_TEST_COVERAGE_GAPS_ROUND2_2026-10-10.md` |
| Landed 2026-10-10 on origin/dev, tooling (same record, not promoted): main_baseline, push_verify and negtest review batch (`1d54d0730`, `2ac609343`, `3d9486bbf`, `c43e0a0f2`, `e5936650a`); submodule pin check fails on bad URL and checks gitlink pushed (`fd1905824`, `ccb7b5d26`, `0122566b5`); mykicadMcp pointer bump (`d70ee7816`); run_all_checks message (`efab45a18`) | None | `docs/audits/` tooling entries 2026-10-10 (`65ed917a3`, `c1605d69a`) |
| Landed 2026-10-10 on origin/dev, build and stack (same record, not promoted): stack budgets re-pinned (`6e5e30b52`, `d93cf774a`, measured 6272 B for bx_flash_worker); SaftyFW trip_seq_next moved to link-free header (`cf3359523`, `2f8192dd2`); SaftyFW build-gate re-entrancy check negtested (`942cefb97`); lint_pages mojibake test (`ae7124b01`, `8eba89bd2`); MCP tool gates audit, 3 HIGH and 11 MED open (`83871f43f`, see that audit for each finding) | None | `docs/audits/` MCP tool gates review 2026-10-10 (`83871f43f`) |
| Promoted to main 2026-10-11: `679ef379a` (squash of dev `6fb350b55`; full suite 0 NEW failures) carries TEST_TRIP WP3 and the dev batch since main `129586d4f`; the "not yet promoted" markers on the rows above are superseded for work in that range. | origin/main `679ef379a` |
| T20 and T26 are untouched; T26 needs `firmware/KilnFW/TODO.md`, which the session is not permitted to read | Those two tasks | M1 |
| The SaftyFW debug probe (CMSIS-DAP, serial E66540F0A36C6E21) has not enumerated since 2026-10-03; every Pico flash and OT-P* case waits on reconnecting it | Pico flashing, OT-P01..05, the Pico relay through recovery | M8 |
| `C:\wt\recboot_csdr53`: the recovery image's own boot-partition read-back patch left `recovery_http.c` broken and the repair was classifier-denied. **Decided 2026-10-04: discard it. DONE 2026-10-04: the read-back was re-implemented fresh from origin/main (`11161e85`, `recovery_boot_verify.c` plus host test and check), so this item is closed** | Recovery-image copy of the `75098657` read-back | `docs/RECOVERY_IMAGE_PLAN.md` |

### Software, doable now — no hardware, no decisions

| Size | Item | Where |
|---|---|---|
| M | **TIMELIMIT (BUILT 2026-12-31; host-tested and target-built, not kiln-verified; `docs/TIME_LIMIT.md`):** the longest firing, whole hours 1 to 168, default 36 h, on the dashboard (everyone sees it, a login changes it, also while a firing runs), in the start popup (warning, one-tap raise), in the backup; the firing ends finished short at its own running time (pauses do not count), `WZR_LIMIT_END` 12 (13 in the cooling after the peak). Open: (a) STALLEND was NOT changed to "what is left of the limit": that ends 5 of 104 healthy rows that finish inside 36 h (`docs/sim/STALLEND_STUDY.md` section TIMELIMIT); owner to confirm the fixed 100 h stays; (b) the LCD shows the end text and a line in the start question, no live limit line (no room on the one-line progress strip); (c) `plateau_goes_on` (12 h) and the deferral estimate can promise a finish after the limit, which the limit then ends (the dashboard warns from the estimate); (d) not seen on a panel or on a real kiln; (e) LEFTOVERS-1 built (host-tested, not kiln-verified): the start check plans from the present kiln temperature and the warm-start step, a refused start puts the old limit back; also a thermocouple ride-through writes TC_LOST / TC_BACK (codes 13, 14) to the event log, and the OFFSETWARN note shows on a zone set to "Same as zone N" (its own offset, as Save posts it). | docs/TIME_LIMIT.md |
| L | **Every fault says what was detected and what to do** — a standing rule, not a closing milestone, so it never fully closes: applies to every fault surface added from here on. All of S6a's own checklist items landed 2026-08-28 | M13 |
| L | **CT clamp attribution — built and verified under both topologies (individual per-zone CTs and shared/summed), re-confirmed 2026-09-19** (host suite 2499/2499, `run_all_checks.ps1` 113/0/0). Nothing software-only remains. Pending, and hardware-gated only: any real PASS or FAIL verdict, and the true envelope settling behaviour at real current — both require a real kiln; this ~4 W bench can only ever produce INCONCLUSIVE, by design. See `docs/CT_ATTRIBUTION_VERIFICATION_PLAN.md`'s status line. | `docs/CT_ATTRIBUTION_VERIFICATION_PLAN.md`; `docs/CT_CHANNEL_MASK.md`; `firmware/SaftyFW/docs/CT_COMMISSIONING_PLAN.md` |
| M | **Recovery image rework -- owner decisions 2026-10-02.** W1-W4 landed (build trims and optional PSRAM, relays held low and LCD status page, validated streaming ESP upload with status/exit/wifi_reset routes, Pico relay from a PSRAM copy, all host-tested and target-built only), and the recovery-image MCP tools landed in `40c04dfd` (plus `flash_recovery`, `e7e8724f`). Also landed 2026-10-02 (detail in `docs/COMPLETED_2026-10.md`): the deliberate entry route `POST /api/ota/esp/recovery_boot`, the boot_guard threshold switch and the `recovery_enter` tool (`e25d8a30`..`24043ba9`); recovery hardening A-G plus the 1 s relay/LCD hold watchdog (`7a3331a8`..`d4eac0f6`); the recovery image made unauthenticated with a random per-boot LCD-only SoftAP passphrase, owner decision 2026-10-02 (`00e99237`, `581278ba`); `recovery_status` rendering of the new keys (`c7bd87d9`). **W5 bench verification (no owner needed, test fixture): the real write, recovery boot, LCD page, AP join and ESP push are done 2026-10-03 (below); still pending: the Pico relay DATA pace and target-slot guard (Pico upload through recovery is blocked, see the last paragraph).** **Bench-verified 2026-10-03 (`docs/BENCH_TEST_LOG.md`):** `flash_recovery` real write with read-back, `recovery_enter` into the image, the LCD page (fits 480x320, SSID, 12-character passphrase, IP), the WPA2 SoftAP joined with the LCD passphrase, `GET /api/recovery/status` (passphrase absent from the JSON, relays verified off, `relay_hold_stack_free` 1952 B of 3072 B), `recovery_push_esp_image` of a clean `4a4b7594` build over the recovery AP (board rebooted into `app`, boot_guard cleared and verified), and `recovery_exit` back to `app` with boot_guard cleared. **Recovery reliability audit 2026-10-04** (read-only review of the image at `e77e8895`) found that an LCD init failure hid the passphrase with no retry and no `lcd_ready` in status, a wrong-length boot_guard blob showed as "none", and draw failures were dropped silently; fixed in `39816057`/`a78fe73c` (init retried with at most 3 capped SX1509 re-resets per boot and only after an expander I2C failure, `lcd_ready`, `lcd_init_attempts`, `lcd_draw_failures`, `lcd_task_stack_free_bytes` and `boot_guard_record` in `/api/recovery/status`, a passphrase log scan over every recovery source file). The wall-clock cap on the Pico VERIFYING state (30 s, expiry reported as `outcome_unknown` with `power_cycle` on `/api/recovery/pico/status`) and the I2C bring-up retry (3 attempts, `relay_io_init_error` in status) landed in `cdfdf944`. The httpd/Wi-Fi come-up stream landed in `9a17648a` (`recovery_http_start()` returns an error and the image retries 3 times, then shows the failure on the LCD; the SoftAP is re-raised after an unexpected AP_STOP; both restart paths are capped at 3 per power cycle by RTC_NOINIT counters in `recovery_health.c`, after which the image stays up with the error shown so JTAG and the LCD stay stable; `http_start_attempts`/`http_last_error` in `/api/recovery/status`; `check_recovery_health.ps1`, 110 assertions, 27 mutants). The bench board's `recovery` partition was refreshed to the `f3a25207` image (`recovery.bin` 771,040 B, built in a clean worktree) via `flash_recovery` on 2026-10-04 with JTAG read-back verification; the board came back running `app` with the safety link up and no trip. The audit's remaining item (boot-partition read-back after every `esp_ota_set_boot_partition`, stalled: the implementer's own patch broke `recovery_http.c` in `C:\\wt\\recboot_csdr53` and the repair was classifier-denied, owner item) landed for the application firmware in `75098657` (2026-10-03): `boot_partition_set_and_verify()` (`firmware/KilnFW/App/drivers/persist/boot_partition_verify.{c,h}`) now wraps every `esp_ota_set_boot_partition` call in KilnFW outside the recovery image, reads the boot partition back and fails loud on mismatch (`ota_http_esp.c` answers 500 naming it; `recovery_switch.c` returns SET_FAILED/false), host-tested. Flashed to the bench board 2026-10-04 from the clean worktree `C:\wt\benchflash_fo2x1x` at `73debf63` via `flash_firmware(kiln_fw_root=...)`: running `app`, build verified, boot_guard cleared and verified, no trip, `startup` readiness item ok, `heap_internal` min_free 17863 B, PID gains unchanged (`docs/BENCH_TEST_LOG.md`). The recovery image's own copy of the fix is still open (the `C:\\wt\\recboot_csdr53` repair is owner-only). **Still pending on the bench:** the boot_guard threshold switch (JTAG reset attempts 2026-10-03 did not provoke it; the healthy mark clears the counter within ~6 s of boot) and the Pico upload through recovery (blocked, the SaftyFW debug probe is disconnected as of 2026-10-03, owner action), proof that `wifi_reset` erased the home credentials (the route was verified 2026-10-03 and the board was exited and re-provisioned over UART the same day, but `wifi_get_networks` was not read between exit and re-provisioning, so the erase is consistent with what was seen, not proven), the "wifi_storage_fail" path, and the no-PSRAM boot. `KILNCTL_RECOVERY_AP_PASSPHRASE` is a documented convention for a human or joiner automation to supply the LCD passphrase; no code reads or prints it, by design (never a call parameter, never echoed). | `docs/RECOVERY_IMAGE_PLAN.md`; `docs/OTA_SINGLE_SLOT.md` |
| **M** | **ESP application auto-updates the Pico's firmware on boot -- owner requirement 2026-09-16.** In source and flashed: both `SaftyFW` slot images embedded in the ESP build, boot-time identity comparison, persisted 3-attempt budget (exhaustion is a `/readiness` warning, only NO_IMAGE and CHAIN_GAP refuse firing), the Pico's reported active slot wins slot selection (2026-10-02), `check_embedded_pico_image_fresh.ps1`, identity scoped to the SaftyFW source paths. The erase-watchdog and CRC defects that blocked the relay are fixed. Pending: a real ESP-driven Pico OTA on hardware end to end (the bench Pico runs a flat image; installing the two-slot bootloader there is NO-GO until the three items in plan section 11 resolve), so the auto-update path is inert on this bench unit and the wire-driven slot selection is bench-unverified. | `docs/PICO_AUTO_UPDATE_PLAN.md`; M8 |
| **L** | **One-step-at-a-time config migration — owner requirement 2026-09-16:** "Each new fw should support migration of the nearest configuration forward allowing a one way one step at a time config update path". From the next schema bump onward, a release that bumps a persisted config version ships exactly one new step (N-1 -> N) and carries **only** that step, so a board more than one version behind cannot read its own config and must be upgraded one release at a time (settled by the owner 2026-09-16 as "one way one step at a time"). **Settled by the owner the same day: forward-only, NOT retroactive** — `convert_versioned_blob_to_current()` (`firmware/KilnFW/App/drivers/persist/zones_config_migrate.c`) stays as the pre-v26 tail, unchanged, and the chain's input floor is v26, so the step table is empty until `ZONES_CFG_VERSION` moves to 27. `ZONES_CFG_VERSION` is **not** bumped by this work. Governs the zones config, the kiln-config slots (`KILN_CFG_STORE_VERSION`, already a real two-step chain and the shape to copy), fire profiles, and the RP2040's `CONFIG_STORE_FORMAT_VERSION`; not the boot-critical NVS items nor the `cfg` partition bridges, which re-use the same versioned blob. Carries three dependent pieces: a per-step `calibration_missing`/`fields_set` policy on the Pico — the actual mechanism that lets a `CONFIG_STORE_FORMAT_VERSION` bump carry the CT normals `i_normal_a` forward instead of forcing recalibration; a firing-blocking quarantine for a newer-than-known blob, closing the "runs on firmware-default PID gains after a rollback, unannounced" hazard; and `tools/check_config_migration_steps.ps1` (landed 2026-09-17 for the zones store; **extended 2026-09-19** to also require a current-version step/macro for kiln-config slots, fire profiles, and the RP2040 store — narrower than the zones rule set for those three, see `docs/CONFIG_MIGRATION_CHAIN.md` §5.1 for exactly what's still deferred per store; **extended again 2026-09-19** to teach the fire-profiles rule the frozen-input `_Static_assert`(sizeof)/`crc32`-last-field discipline that store's code already had but the check did not yet inspect — `test_check_config_migration_steps.ps1` now 22 assertions, up from 18), failing a build that bumps `ZONES_CFG_VERSION` without its step, its frozen-struct asserts and its captured-blob test. Testing is deliberately asymmetric: the existing tail keeps the coverage it has, every new step owes a real captured blob at its input version from the day it lands. All four owner decisions are now settled (one step only; steps expire past a fixed age; quarantine firing; mandatory pre-bump blob capture). **The blocking prerequisite (a migrated blob was never written back on the ordinary `nvs_load()` load path) is CLOSED, corrected 2026-09-17** — `d3f74d67` persists a migrated blob immediately, read-back verified, and `6985c89b` surfaces a write-back verify failure to the operator (`zones_cfg_migration_persist_fault_t`, wired through `/api/status` and the LCD trip strip). See `docs/CONFIG_MIGRATION_CHAIN.md` §1.6, itself corrected the same day. The step table itself is still empty pending the first schema bump past v26 | `docs/CONFIG_MIGRATION_CHAIN.md`; `docs/PICO_AUTO_UPDATE_PLAN.md`; `docs/OTA_SINGLE_SLOT.md` |
| **S** | **PC-side arbitrary-jump config converter — owner request 2026-09-17.** Firmware stays one-step-only (row above); this is the separate PC-side tool that jumps any version to any other, best-effort, file-only, never touches a board. Landed: `tools/PcTools/src/kilnctrl/config_convert.py` (CLI `tools/PcTools/scripts/config_convert.py`, MCP `convert_config`), covering the `kilnctl_backup` document, the `kilnctl_profile_blob` raw-NVS wrapper (v1-v4), and (2026-09-23) the `kilnctl_safety_config_blob` wrapper for SaftyFW's raw `config_store_record_t` (v1-v3 decode, v3-only encode — firmware has no pack path for v1/v2), plus a mirror-drift check (`tools/check_config_convert_mirror.py`, negative-tested, now also covering `CONFIG_STORE_FORMAT_VERSION`). Review before landing caught the CRC being computed over the body only, where firmware's `compute_profile_crc()` covers the whole struct with `crc32` zeroed; fixed, decode now verifies the CRC too. **2026-09-24:** added the ESP's raw `zones_cfg_t` blob (`kilnctl_zones_blob`) and `kiln_cfg_store`'s `kilnpkg.json` package format (`kilnctl_kiln_package`) in three stages. Stage 1 decodes/encodes byte-exactly the CURRENT `ZONES_CFG_VERSION` (26, 896-byte blob) only, its layout hand-derived from `zone_cfg_t`/`zone_timing_profile_t` (natural C alignment, no `#pragma pack`) and cross-checked against firmware's own frozen-struct `_Static_assert(sizeof/offsetof)` lines for `zone_cfg_v23_t`/`v24_t`/`v25_t` plus an independent match against `ZONES_CONFIG_BLOB_MAX_SIZE`; `tools/check_config_convert_mirror.py` now also mirrors `ZONES_CFG_VERSION`/`ZONE_NAME_MAX_LEN`/`TIMING_PROFILE_NAME_MAX_LEN`/`SRC_GROUP_COUNT`/`ZONES_CONFIG_BLOB_MAX_SIZE`, negative-tested. Stage 2 (porting `zones_config_migrate.c`'s older-version chain, 25 historical versions) was assessed and explicitly NOT attempted this pass — firmware converts an arbitrary historical version straight to current in one function rather than a chained N-1→N step, so each version needs its own firmware-derived test vector; `decode_zones_blob`/`convert_zones_blob` refuse any non-current version by name rather than guessing. Stage 3 (`kiln_package`/`kilnpkg.json`, `convert_kiln_package`) landed on top of Stage 1, mirroring `kiln_package_compute_hash()`'s byte-buffer/CRC32 algorithm in Python; also fixed a pre-existing doc bug (the module's old comment named the kind `kilnctl_kiln_cfg_package`, firmware's real `KILN_PKG_KIND` is `kilnctl_kiln_package`) (61 tests in `test_config_convert.py` as of 2026-09-24). See `docs/CONFIG_MIGRATION_CHAIN.md` §7. | `docs/CONFIG_MIGRATION_CHAIN_PLAN.md`; `docs/CONFIG_MIGRATION_CHAIN.md` |
| **L** | **LCD dashboard and profiles rework -- owner request 2026-09-19.** All seven items are in source and flashed. Bench-verified by webcam 2026-09-20: items 5, 6, 7; 2026-10-04 on `a1232077`: items 1 (home name button opens the picker) and 4 (relay-life reset gone), and item 2's list and New-button presence. Item 2's New tap verified 2026-10-04 on `7e31cafd`: the Add glyph (rightmost header target on the manage page Settings -> Configuration -> Profiles; the home-page `profile_picker` has no New button by design, `add_cb` is set only with `manage`) opens `profile_builder_zones`, page name read from firmware and the webcam frame showing "New Profile -- Name & Zones"; the glyph has no text label so `click_by_name("New")` cannot reach it, only `touch_inject` can. Items 1 and 3 closed 2026-10-04 on `7e31cafd` with a 1-minute `M18C_TEST` heat run (40 C target): while firing the home name button is absent from the tap-target list (`click_by_name("M18C_TEST")` returns `not_found`, firmware exposes no separate disabled flag) and the webcam frame shows it greyed; the four relay pills read green (R above 30, G above 130) for every zone the executor reported on and blue (R below 20) for every zone off and for all four after stop, sampled numerically 8x8 at the pill centres against a bezel reference. Nothing remains open in this row. Detail: `firmware/KilnFW/docs/UI_PLAN.md` section 6. | `firmware/KilnFW/docs/UI_PLAN.md` |
| **L** | **Thorough OTA testing of both processors -- owner request 2026-09-19.** Case bodies for suite OT (OT-E01..12, OT-P01..05) and the `ota_matrix_run` MCP tool (hard `confirm is True` gate, `dry_run`, fail-closed run-level gate) are implemented; the matrix is unit-tested with a fake board. Real hardware so far: only OT-B01, PASS on 2026-10-01 (run `20261001T072647Z_ota`, `outcome=no_trip`) and again 2026-10-03 (run `20261003T155642Z_ota_ota_b01_4a4b7594`, Pico boot_id 42 to 87, no S6a), so `sw_reset` of both processors does not latch S6a. OT-P* cases are blocked: the SaftyFW debug probe (serial E66540F0A36C6E21) is not enumerated as of 2026-10-03 (owner action: reconnect it) and `pico_update` is deliberately off. Every image-dependent case SKIPs without an `ota_*` image parameter. **OT-E01 found a firmware defect 2026-10-03:** pushing an ESP image to the running `app` partition (single-slot design) returned HTTP 500 and the board reset with a TASK_WDT panic (`logs/bench_test/20261003T195937Z_ota_ot_4a4b7594/`, `docs/BENCH_TEST_LOG.md`). Fixed in two commits in `C:\wt\otafix_r2i1yr` (`eefbbd6c` 409 refusal when the target is the running partition; `4c64bfc8` refusal body drain plus the 401/403 close rule and `tools/check_ota_esp_refuses_running_target.ps1`), reviewed SHIP, flashed to the bench board and re-verified 2026-10-03 (OT-E01 409 with body and continuous uptime, OT-E09 401, OT-E10, OT-E12 all PASS; OT-E02 NOT_RUN under the single-slot design). Both firmware commits are on origin/main as `9faed0e5` and `652eb695`. **Matrix run with images 2026-10-03** (`20261003T223938Z_ota_ot_410c346c_rerun`, server at `410c346c`): OT-E01, E03, E04, E05, E09, E12 all PASS on the fixed firmware; three harness defects found by the first run (readback inside the ~6.6 s refusal drain window, a vacuous E05 on a missing image file, unsessioned pushes closed by the 4096 B rule) are fixed in `f08e554a`/`cf9dd550`/`410c346c`. Still pending: OT-E10 (needs a user-tier account in `KILNCTL_WEB_USER_USERNAME`/`KILNCTL_WEB_USER_PASSWORD`, owner item), OT-E07/E08 (`allow_heat=True`), OT-E11 (recovery W5). OT-E11 has no recorded run in `docs/BENCH_TEST_LOG.md`; its recovery prerequisites (`recovery_enter`, `recovery_push_esp_image`) were bench-verified 2026-10-03 (row M). **Landed 2026-10-02, bench verification pending (venv repair):** the Pico bootloader slot-linkage check before PENDING_VERIFY, the slot trailer in `UPDATE_STATUS` and the 8 s pre-jump watchdog (`79264f5f`..`d7d6e9fc`); S7 single-flight guard for every Pico safety-config writer (`beaab290`..`b8c3e4a8`; the synchronous HTTP writers now claim it as `HTTP_SYNC` and boot recovery retries, see `docs/COMPLETED_2026-10.md`; the 409 against a running sweep was verified on hardware 2026-10-03; two racing HTTP_SYNC callers cannot be observed because httpd serialises them). A3's after-change coredump-erase stall measured 2026-10-04 on `7e31cafd`: `crash_report_clear(confirm=True)` on a present-and-acknowledged record with an 872,352 B coredump image completed in under 5.4 s wall clock including tool overhead (one sample), read-back confirmed `present=False`, board and link stayed up, uptime continuous; the coredump was saved first (`firmware/KilnFW/coredump_archive/coredump-f074e62a3a69.bin`, the 2026-10-03 OT-E01 TASK_WDT panic). | M8; `docs/BENCH_TEST_SYSTEM_PLAN.md`; `firmware/CommonFW/docs/UPDATE_PROTOCOL.md`; `docs/OTA_SINGLE_SLOT.md` |
| **L** | **Standardized bench test system -- owner request 2026-09-19.** Waves 0-4 are implemented (`tools/PcTools/src/kilnctrl/bench_test/`, `bench_test_run`/`bench_test_list`/`bench_test_last`, `tools/bench_test.ps1`, case bodies for suites ST/FL/SK/OT/AT/HP/WEB/LCD/SP). Real-hardware record so far: heat suite HP-01..08 fixed and passing after harness fixes, LCD-08/09/14/16/19/21 and LCD-22..25 PASS, stack suite SK-01..04 PASS on `eb83c1ac` with idle, `web_ui_open` and `mid_firing` baselines committed, web suite render-only rows clean. No firmware defect found by any FAIL so far. Recovery entry/exit ran on hardware 2026-10-03 (`docs/BENCH_TEST_LOG.md`); the HP-07 trip-clear window fix `2570f751` was exercised live 2026-10-03 (PASS, clear in 0.92 s); one earlier HP-07 run that day saw relay on but no heater current, tracked as a possible fixture connection issue. Pending: OT-E11 and LCD-20 (no run recorded in `docs/BENCH_TEST_LOG.md`; recovery entry and push were bench-verified 2026-10-03), suite OT against real hardware; AT ran again 2026-10-03 on the running firmware (`20261003T224803Z_autotune_at_410c346c`): AT-01/02/03 PASS, AT-04 INCONCLUSIVE as a fixture limit (relay guard saw a 1.37 C peak-to-peak swing, needs 2.00 C; since 2026-10-04 the reason also states the fixture's peak temperature and elapsed time against the required setpoint, thresholds unchanged; the case now records `swing_pp_c` and `abort_reason` on every path, including the early returns, `a33fafdf` and `e77e8895`, both on origin/main), AT-05 a harness false FAIL on the `/api/autotune/matrix` wire shape, fixed in `b7decf35`/`cdf0b7cc`; a full re-run through the runner waits on the main-tree fast-forward so the server carries that code. OT-E07/OT-E08 harness fix landed 2026-10-04 (`f2aafa2f`..`0ae62a1a`, four review rounds): with `allow_heat=True` the cases start and stop their own firing/autotune, run verified teardown on every start failure, SKIP on a tainted run, a busy executor or active autotune, a refused start, or a missing image path, all before any ramp-assist write; the hardware run is still pending. Stack suite re-run 2026-10-04 on `a1232077`: SK-03/04 PASS, SK-01/02 INCONCLUSIVE until the owner captures baselines; the full web suite was not run (launch blocked by the permission classifier, suite is classified mutating; owner to run or allow). Per-run detail lives in `docs/BENCH_TEST_LOG.md`. The PcTools pytest runners (`run_pctools_tests`, the `pctools_pytest` regression gate) no longer report green when an xdist worker dies or tests go missing: `f17acdbd`/`e4cfbe2b` (2026-10-04) fail a run on a "node down" line or a collected-versus-reported shortfall even when pytest exits 0, and pass a 300 s per-test timeout. HP cases now record heater current from the UART safety-status cache during the heat and the preflight confirms the firmware version against the ELF (`e958e7d9`..`48bb8eaf`, landed 2026-10-04 after four review rounds; the CT topology-fallback marker is one constant in `devices_safety.py` shared by the status renderer, the parser and the tests); a hardware run of these HP changes waits on the main-tree fast-forward, since the running MCP server imports the main tree. **Addressed in software 2026-10-03, bench-unverified (board was in the recovery image):** the B3 stall after taking `logs/bench_test/.board_lock` is now diagnosable and bounded (`7090b0c5`: run directory and a redacted `runner.log` are created right after the lock, preflight and teardown run on bounded threads, 120 s and 60 s, a stalled preflight fails the run naming its last step and skips teardown); AT-01/02/04 now disable ramp assist for the case and restore it afterward, a failed restore marks the run TAINTED (`21195261`); B7 `ZONE_GRAPHIC` now has the read-only case WEB-ZONE-14 (`cceabd17`, full suite only; its judge PASSED by hand against the live `GET /api/zones` on 2026-10-03, the full-suite run is still pending). The other two still need a run on hardware. **Landed 2026-10-03:** `65108980` makes `log_tap_targets()` report hidden lv_buttonmatrix keys with `hidden=true` so `click_by_name` answers "hidden" consistently, and reports disabled keys normally (the pre-existing gap where the generic path skipped HIDDEN whole widgets closed in `f2e58657`, 2026-10-04: a final hidden pass in `log_tap_targets`, run only while `kiln_ui_click_by_name()` collects, reports whole hidden widgets so a tap on one answers HIDDEN rather than NOT_FOUND; LIST_TAP_TARGETS output unchanged, frame size unchanged at 144 B; the log-only follow-up landed in `fec20423`: the hidden pass runs only for a click collect, never for a log dump, so the collect flag cannot leak into a concurrent `LOG_TAP_TARGETS` dump); `4a13f140` adds a pytest `slow` marker so the 12-minute `test_ramp_assist_cone_scale.py` classes run only under `KILNCTL_SLOW_TESTS=1` or `-m slow`, with `run_pctools_tests` and `tools/regression_suite.py` exporting it and passing `-rfEs`, and `pytest_verdict` failing loud on a `KILNCTL_SLOW_TESTS` skip in a run that should have set it, which closes the test-pollution/"node down" investigation (no crash existed, only that one file's runtime); `43d79863`/`88a799c1`/`fded5558` move `mcp`/`_tool` into `mcp_server_core.py` so the 39 `mcp_server_*` submodules no longer import the aggregate at import time (202 decorator sites now `@_core._tool()`, tool count 207 unchanged; the `-m` launcher fallback now imports `main` instead of running the module twice). None of the PcTools changes is live on the bench until the main-tree fast-forward and a kilnctrl server restart. | `docs/BENCH_TEST_SYSTEM_PLAN.md`; `docs/BENCH_TEST_LOG.md` |
| **M** | **Edit the running profile mid-firing, from the web UI -- delivered 2026-09-19** (detail in `docs/COMPLETED_2026-10.md`; bench PASS 2026-09-29 and 2026-10-01). No bench leftover (the stray "LiveEditTest" profile was already gone on 2026-10-03; slot 0 holds `M18C_TEST`). On 2026-10-04 the bench env-var credentials (`KILNCTL_WEB_USERNAME`/`KILNCTL_WEB_PASSWORD`) logged in as administrator (web auth on, unauthenticated `GET /api/zones` 401; ADMIN-tier `totp_enroll_status` and `POST /api/ota/esp/boot_guard_reset` both succeeded through `http_auth.urlopen()`), so the stored `kiln_auth` record and the env vars agree; the 2026-09-21 401 predates the 2026-09-21 `web_auth_setup` bootstrap. | `docs/LIVE_PROFILE_EDIT_PLAN.md` |
| **L** | **100 user profile slots plus a live-edit slot -- owner request 2026-09-19.** Done: all 12 plan tasks, including the 2026-09-20 bench migration (new partition table, `cfg` grown to 0x250000, `profiles_http.c` fallback moved out of internal DRAM, guarded by `check_kilnfw_dram_bss_budget.ps1`). The cfg reformat is done: `GET /api/cfgfs` on 2026-10-03 reported the volume mounted at 2,424,832 B total (the full 0x250000 partition), 61,440 B used, 8 files, so nothing is pending here. | `docs/PROFILE_SLOTS_100.md` |
| **L** | **Update from GitHub release (web GUI) -- owner request 2026-10-04. Plan written; M1 in progress: WP1 and WP3 landed 2026-10-04, WP2 (partition split) landed 2026-10-04 (`b78e8701` + `12d193aa`), one-time JTAG flash done (bench-verified 2026-10-04, `OTA_SINGLE_SLOT` section 10); WP4 stager landed (`e4ebc0aa`, `d2cdeb69`: ADMIN `POST /api/update/stage`, `/stage/clear`, `GET /api/update/stage`, header-last power-cut-safe stage write with sha256 verify; host-tested only); WP5 recovery apply landed 2026-10-05 (`5dc6d34e`, advisories `dbb625db`; `recovery.bin` 780,560 B; host-tested, bench-untested); WP6 (UI/MCP) landed 2026-10-05 for the stage (page section, `update_status`/`update_stage_upload`/`update_stage_clear`; Install button and `update_apply` still stubbed); OT-G06 (app clears a stale stage matching the running image) landed app-side 2026-10-05, host-tested and target-built, bench-untested (the power-cut bench case is still owed). The MCP tools `recovery_apply_staged`/`recovery_apply_status` landed (`238b44e3`). WP10 (2026-10-06): the page's GitHub card and Install button (posts `recovery_boot`; Apply on the recovery page) plus MCP `update_check`/`update_stage_release`/`update_fetch_status`/`update_fetch_cancel`/`update_get_settings`/`update_set_settings` implemented, host/page-tested and target-built, bench-untested; `update_check` now reports `http_status` on a failed check (`e35f2108`). OT-G01..G06 (the GitHub-release update cases of the `ota` suite, `docs/BENCH_TEST_SYSTEM_PLAN.md` section 3.4) landed 2026-10-06 (`55178463`, `ac258429`; review fixes `c8548771`: clear every leftover stage, cancel unfinished fetch jobs, strict G02/G05/G06), unit-tested with a fake board only, never run on hardware. Pending: a bench run of that flow, and a bench test of the apply path including a power cut during the first pending-verify boot.** Owner decisions 2026-10-04: the board downloads the release itself; phone/PC upload over the normal Wi-Fi into a stage area is kept (recovery-AP upload stays as fallback); semver tags, first release `v1.0.0` once stable; downgrade refused by default with an ADMIN typed-confirm override. The repo to update from is a changeable setting (default `budarriola/kilnCtl`, M2, included in backup). Design: the application cannot write its own `app` slot, so a new `stage` partition (app shrinks to 4 MB, one-time JTAG table flash) is filled by the application and installed by the recovery image (`apply_staged`, boot partition set only after `esp_image_verify`). M1 = stage partition + ADMIN stage upload over normal Wi-Fi + recovery apply, no TLS; M2 = board HTTPS download + repo setting (TLS memory gated on the 8192 B floor and login KDF latency); M3 = signing, REMOVED by owner decision 2026-10-07 (do not reintroduce). `tools/make_release.ps1` (REST upload, `gh` absent) landed 2026-10-04 (`c2cd5dac`, with `docs/RELEASING.md`); the live GitHub hop is still unverified; `-NotesFile`, a generated git-log release body and the gates record `docs/release_gates.json` (`tools/release_gates.py`; a stable `-Publish` is refused while any gate is open unless `-AllowOpenGates`) landed 2026-10-06, 15 of 16 gates open. M2 TLS spike (`2d7bfb0d`, `CONFIG_KILNCTL_TLS_SPIKE` default n; bench `f2402dda`/`95ffd91a`): min free internal 20639 B (PASS vs the 8192 B floor), handshake about 2.7-3.9 s with verified cert, asset/redirect hop untested (hop 0 returned 404); **gate (b) FAILED**: a web login during the fetch caused TASK_WDT (IDLE0 starved by the spike task, priority 3 pinned to core 0, in ECDH). Production WP8 fetch task must run on core 1 or unpinned (host allowlist, at most 3 hops, PSRAM buffers) and gate (b) must be re-run before WP8 is done. WP9 settings/backup landed 2026-10-05 (`update_repo` setting, ADMIN `/api/update/settings`, backup export/import, `/api/cfgfs` row; host-tested and target-built, bench-untested). WP9 review fixes landed in `5e6a26f4` (dots rule, %00/backslash refusal, canonical default, cfgfs row, mode-gate action, locking). WP8 TLS fetch landed 2026-10-06 (`40f5635b`..`bc3bfde7`: ADMIN `/api/update/check`, `/download`, `GET /api/update/fetch`, `POST /api/update/fetch/cancel`; TLS option D enforced by `#error`; heat refused while a fetch job is busy; host-tested and target-built, `.dram0.bss` 100296 of 101000 B). Remaining M2: **WP8 bench 2026-10-06 (firmware 9662c3fe): gate (a) PASS for the API hop (check reaches api.github.com over TLS, 404 on budarriola/kilnCtl = no release, 200 plus parse on a public repo), gate (b) PASS (web login during the handshake took 0.56 s, no TASK_WDT, no reboot, heap_internal min_free 17859 B); the asset/redirect hop is STILL UNVERIFIED (needs a repo whose latest release carries `KilnCtrl-<tag>.bin` and `release.json`, so a real release must be cut first).** See `docs/BENCH_TEST_LOG.md` 2026-10-06 WP8. `v1.0.0` is cut when the project is stable. WP3 pure update logic landed (`d7f39070`); WP2 partition split landed (`b78e8701` + `12d193aa`): `app` 0x210000/0x400000, `stage` 0x610000/0x400000, `recovery` 0xA10000 unchanged; `KilnCtrl.bin` 2,582,608 of 4,194,304 B; new gate `tools/check_app_image_size.py`; one-time JTAG flash done (bench-verified 2026-10-04, `OTA_SINGLE_SLOT` section 10). Release signing: REMOVED by owner decision 2026-10-07 (a release is accepted when it is for the correct project: project-identity check, `firmware/KilnFW/App/drivers/update/update_stage.c:230-241`); do not reintroduce. Pre-release discovery landed 2026-10-06 (check with `allow_prerelease=1` reads `releases?per_page=5`, highest semver non-draft; GitHub's `/releases/latest` hides pre-releases; bench-untested) Unattended install (`POST /api/update/install`, recovery applies the verified stage with no PC, 3-attempt bound) landed 2026-10-13, host-tested and target-built, bench-untested.. | `docs/GITHUB_RELEASE_UPDATE_PLAN.md` |
| **M** | **RELAYPATH: P4 later.** Recorder and fetched wear (P2) and the static check (P3) are in (RELAYREC); the owner holding a failed OFF and retrying it (P4, after P2 has been in use) is what remains, with D7 (some failed OFF commands are only logged). P1b (raw register write cannot reach relay pins) is separate. P5 is not planned. | `owners/kiln_io_owner.c` |
| **M** | **AGEWATCH: element ageing measurement (owner decision 2026-12-28; built, host-simulated, not kiln-verified; `docs/sim/AGEWATCH_STUDY.md`).** Measurement, dashboard card, LCD line, event, "Measure again" and the notice before a start are in. Hard rule: nothing in guards, trips, refusals, duty, gains or the safety link reads it (`tools/check_element_watch_isolation.ps1`). **Still to do:** set `EW_MIN_ON_A` (now a guess, 0.5 A) to at least 10 times the measured current noise of the smallest element from the first recorded real firing; remove `adaptive_tune*` once that firing shows the measurement works. **LOW:** the record is not in the backup (a new device starts measuring; the kiln's own backup deletes it after a changed thermocouple offset, element power or kiln volume, KNOWN_ISSUES). | `persist/element_watch*.c`, `persist/telemetry_log.c`, `docs/sim/AGEWATCH_STUDY.md` |
| S | **Backup export does not round-trip through import -- fix landed 2026-10-04 (`82ac2ad0`), bench-verified 2026-10-04 on `14d23a1d`: zones, profiles, timing byte-identical after re-export, PID/coupling unchanged. Follow-up on the `kiln_configs` change across the import (Pico param flags 0 to 1, active config ESP blob bytes 440 and 688, package hash) diagnosed: `zones_config_set_tuning_quality_no_save()` bumps `tuning_seq` unconditionally on import (`zones_config_accessors.c:2200`, called from `backup_import.c:2490`); `tuning_seq` is in `pkg_hash`, so each import duplicates the active slot. Fix landed 2026-10-04 (`aea29836`): the backup import now compares tuning floats through the shared "%.3f" format, so a re-import should no longer duplicate `kiln_configs`; **Reopened 2026-10-05 (bench still showed a `kiln_configs` zone `tuning_seq` bump (13 to 14) on import with `14a112a5`/`aea29836` in the running build); fixed 2026-10-05: `tuning_seq` no longer bumps on an identity import (`4d4b2f68`), the `kiln_cfg_store` Pico half is not captured from an unfetched cache (`4e651d3b`), duplicate zone indices are refused (`493ad099`), the recapture poll is gated on `has_data` and save-as-new is refused while unfetched (`00ddbe56`), and `GET /api/kiln_configs` reports `pico_half_recapture_pending` and `has_data`. The export-side round-trip drift is fixed (`74056f6c`: plant model floats; `c0fefe16`: every blob-visible float printed exact at %.9g) and the bench backup round trip passed in the 2026-10-05 re-soak on `c0fefe16` (`6704f4d3`). In progress: cleanup of the old "(2)"/"(3)" duplicates. Known limitation: a slot captured from an uncommissioned Pico applies "successfully" while the Pico keeps its old values.** The "re-importing a board's own export fails with HTTP 400 `no abs_max_temp_c ceiling set`" defect is fixed: the restore path passes `allow_unset_ceiling` (`kiln_cfg_store.c`, ~2269-2300; a set ceiling is still checked), covered by `test_restore_path_accepts_unset_ceiling_but_still_checks_a_set_one` in `test_kiln_cfg_store.c`. | `fee835fa`/`b4bad2c7` (earlier import fix) |
| M | **Startup-fault firing gate -- decided 2026-10-04, implemented; bench check done 2026-10-04 on `14d23a1d` (`startup_guard9` readiness item ok).** A guard-9 startup failure BLOCKS a firing; a PC-link-watchdog startup failure is advisory (readiness warning only). Follows the M13 third sweep, which latches both but gates neither (the `READINESS_GATE_KEY_*` set is unchanged until this lands). | M13 |
| L | **CLOSED 2026-10-04: SAFETY_CASE H5 and H9 mitigations.** H5 (heat-rise check) is done as the existing thermal_guard guard 1 (`THERMAL_GUARD_TRIP_HEATING_FAILED`), no new code; residual gaps (a)-(d) are in SAFETY_CASE H5. H9 CT alarm bench-checked on `14d23a1d` (`ct_leak_alarm` ok, `/api/status` `ct_leak` false at idle; only the no-fault state observed). | `docs/SAFETY_CASE.md` H5, H9 |
| M | **Unattended release test set -- owner request 2026-10-13.** bench_test suite `release` (`cases_release.py`, `docs/BENCH_TEST_SYSTEM_PLAN.md` section 3.12): RL-A01 health, RL-B01 safety test trip, RL-C01 short heat profile (`target` bench or kiln, needs `allow_heat`), RL-D01 OTA check/stage/clear (install via `update_install_staged` when present, `ota_install=True`), RL-E01 web+LCD smoke, RL-F01 final health vs baseline, RL-V01 verdict line per phase; run with `bench_test_run/start(suite="release", ...)`, no new MCP tool; wired into `docs/release_gates.json` gate `bench-pass-7d` and `release_gates.py bench-evidence`. Fake-board tested only; live bench run pending. | `docs/BENCH_TEST_SYSTEM_PLAN.md` |
| M | **Pico TEST_TRIP link command plus F6 clear binding, kilnlink 17 -> 18 -- owner decision 2026-10-10.** Admin-only `TEST_TRIP` (0x2E/0x2F) latches a dedicated reason through the real trip path and clears only by the normal clear rules, so AX-T02 and the trip-path cases run unattended; F6 (bind CLEAR_TRIP to the Pico boot_id) rides in the same bump. Owner answered the four questions 2026-10-10 (reason 4 / mask 0x0008, F6 refuse-until-ANNOUNCE with 30 s fallback, hold to `trip_verify_s`, 10 s rate limit). WP1 (CommonFW wire, version 18, codecs, tests, LINK_PROTOCOL.md) landed on dev; WP2 (SaftyFW) landed on dev; WP3 (KilnFW, MCP) landed on dev; WP4 (bench cases) and WP5 (reflash) next. Lands with a coordinated dual reflash. | `docs/TEST_TRIP_PLAN.md` |
| M | **Web GUI navigation reorganisation and diagnostics flash totals -- owner request 2026-10-04, landed `c44133d5` (browser check PASS 2026-10-08 on `d05d2411`, `docs/BENCH_TEST_LOG.md`).** Move Diagnostics under System and Ready to fire under Kiln setup; the diagnostics memory view shows total allocated flash, and the running image as used of its partition. | web GUI |
| - | **Landed 2026-12-19/20 on origin/dev (host and sim tests; nothing run on hardware):** the autotune feasibility check warns instead of refusing; autotune/sweep runs open the dashboard and the result is saved there, tile colours match the graph; time-left for an open-ended autotune dwell; identification on the measured temperature (sheath lag); the sheath-lag lead capped by temperature (ESP and Pico); guard 3 lag-aware settle and current-sensor evidence; the cone hold clock starts at the median zone (witness segment); guard 4 exemption for a zone that is off and falling (g4cool, the no-model requirement scales with temperature, SAFETY_CASE guard 4, `docs/sim/TUBE_LAG_STUDY.md` section 8) | `docs/SAFETY_CASE.md`, `docs/sim/TUBE_LAG_STUDY.md`, `docs/WITNESS_CONE.md` |
| M | The witness forecast should treat a not-yet-arrived zone like a stalled zone: tried 2026-12-20 and removed in review (a prototype was built and withdrawn on 2026-12-20; the flag can only lengthen the shared hold, so arrived zones over-fire toward the guard cap; "stuck at its recent mean" is the most pessimistic model for a zone that is still climbing; no hysteresis, no RUNNING gate, vanished when the gate budget ran out; the sim emulated a different rule). A new version needs a RUNNING gate, hysteresis, a climb at the measured settle slope with "stuck" only when the projection does not arrive, and a harness with the look and hold solve that runs the real predicate (`sim_tube_study` has none) | `docs/WITNESS_CONE.md` |
| M | End of a cool-down (coolend, review fixes and delta fixes (M1 means, L1 band flag) landed in the worktree, pending the coordinator batch): open only the small-leak gap (a weld under about 3 percent of full power holding a zone flat below guard 4's switch point is ended by the 30 min no-progress bound, not tripped; joint gap with the guard 3 margin widening), the full-power-cut tube catch-up above the switch point (legacy rule, dev-identical) and re-checking `g4_tail_rise` and the bound against tcdrop's held readings at rebase. See KNOWN_ISSUES CL-03 and SAFETY_CASE guard 4. |
| - | **Landed 2026-12-21 on a worktree branch (wizsize; host, sim and target build; PcTools mirror):** owner decision 2026-12-21, the setup wizard asks the kiln size (optional, plain words, lengths follow the temperature unit, same box on the Zones page). Stored as `kiln_volume_dl` in the zones config (version 30, `zones_cfg_step_v29_to_v30`, 0 = not entered). First heat of the all-zones autotune: expected rate 120 x kW / liters, limited only above 20 C/min and only until the first response (AUZ-01: aborts 40 of 70 -> 0 of 70 on the small presets; size unknown is bit-identical to origin/dev). Backup, kiln slots and the PcTools mirror carry the size. Open: the first minimum pulse still overshoots tiny kilns; no brick/fiber question (reopen with data from a real small kiln) | `docs/sim/WIZSIZE_STUDY.md` |
| M | Small underpowered presets overshoot a hold by up to 14.5 C once the guard 1/2 false trips are gone (previously hidden by the trip). `small_tau30_pwr0p7@fitfail` `e3y_cone_over` is also 0.513, outside the 0.35 band (pinned at 0.616) | `docs/sim/GUARD12_STUDY.md` |
| M | **PEAK-RIPPLE (package peakfix, host and sim only; built and measured on the real executor 2026-12-21):** relay ripple stretches the hold timer. Built part H only (owner ruling 2026-12-21): the peak hold also ends on heat work (0.98 of the plan to the end of the hold) once every driving zone has arrived and 75 percent of the programmed hold has passed since; off for a run with a weak-zone release or candidate; time end stays the bound; no ripple filter. Real-executor rows done: 84 rows, 28 outside +/-0.35 cone on dev (20 without 8 trip rows) against 24 (16); nominal x1 hold-10 cone 6 / cone 10 now within +0.05 of zero; the fast x1 cone 6 hold-10 row (+0.74) and the hold-0 rows are not fixed (weak-zone exclusion). Open: low holds (120 C, 600 C) still stretch, cause unknown; the open-circuit and tcstep fault rows were not run. | `docs/KNOWN_ISSUES.md` PEAK-RIPPLE, `docs/sim/PEAKWAIT_STUDY.md` |
| H | Hold rows of G12-01 (`docs/KNOWN_ISSUES.md`) stay open: a noisy frozen thermocouple at a 1200 C hold is stopped only by the Pico (bare 5553 s, 1227 C true) or guard 3 (tube 5422 s, 1240 C true); the mid-ramp rows are closed by the autotune-time gains (2 x 2 table and robustness rows in `docs/sim/FROZENTC_STUDY.md`: the gate does not change them, gains with a very long integral time bring the late detection back). Consequence: a reading stuck near its setpoint in a peak hold lets the zone run up to 27 C (bare) or 40 C (tube) over the hold temperature by the end of one hour; the Pico ceiling or guard 3 trips in the cool-down. Candidates P (probe, built and dropped), M, R, D, E and F measured: none separates the stuck zone from healthy rows. Next: a new signal or an owner decision to accept the hold rows. | `docs/sim/FROZENTC_STUDY.md` |
| H | **atswing, 2026-12-23 (host sims, target build; not bench-verified):** the all-zones relay swing bar tapers from 2 h at 1000 C to 1 h at 1100 C, so a healthy zone is no longer ended by the swing guard at normal firing temperatures (19 of 82 relay rows fixed; no change at 910 C; fault rows at 1200 C unchanged against swing check off). Known residual: above 1100 C a stalled zone with a drifting reading is no longer ended (ATHIGH_STUDY 9.5). Open: other athigh defects (`docs/sim/ATHIGH_STUDY.md` sections 7 and 9). |
| M | **SIZEPOW (measured 2026-12-23, owner decision pending): do the kiln size and power inputs help?** `docs/sim/SIZEPOW_STUDY.md`. Size and power feed only the pulsed first heat (measured value on small fast kilns) and the current sweep check. Every sim plant has the same size and power, so an estimate from size, power and maximum equals a function of the stated temperature: mean start-estimate error -2.65 h today, -0.34 h with it, 0 h (mean absolute 1.4 h) for the best temperature-only function; a warning at 13.6 h would catch 79 of 110 long no-result runs and wrongly warn 17 of 64 good ones (today none). No useful pre-autotune firing warning (every threshold warns healthy rows). Recommended: fix the start estimate, ask size and power once with an explicit "I do not know", do not make them required. Start estimate FIXED by ATEST 2026-12-23 and reworked after review: the estimate uses a default first-heat rate of 6.4 C/min when size and power are unknown (size and power are not required), the warning starts at 1138 C on a 1300 C kiln with wizard defaults, the refusal is unchanged. Re-measured on current dev outcomes (1290 C rows excluded): no-result runs warned 22, not warned 7; stored-result runs warned 30, not warned 47; fit-plant kilns store a result up to 1220 C while 1.5 times heavier ones mostly do not (7 of 9 at 1200 C), so the warning text is conditional (section 10 of the study); size and power inputs still owner decision. |
| M | **G4FOLLOW (owner chose true follow 2026-12-24; BUILT 2026-12-24 as rule E, host-simulated, not kiln-verified, not landed):** production firmware in worktree commit `g4follow3` (`docs/sim/G4FOLLOW_STUDY.md` section 11): 120 s relay-on current window per zone, own and peers at least 1.5 A with 20 relay-on s, own/nameplate at most 0.75 of the peers' mean (H1 ruling 2026-12-24; plain currents at most 0.65 when any `coil_power_w` is unset, which is the default on a wizard-only kiln), one hand-off per firing; sim: 420 fault, 36 dead, 160 healthy rows 0 changed, 84 weak rows 1 changed (better, DONE), with nameplates a healthy 30 percent smaller element with a false-low reading faults as today (without nameplates, 0.7 element with 0.7 heat loss: 0 hand-offs of 18 rows, identical to dev; the former 8 of 18 no-nameplate hand-offs are gone; a correctly sized element at 0.6 of its peers hands off in 14 of 18 rows and at 0.5 in 5 of 18, the documented residual (17 of those 19 end closer to target than dev in every zone; 2 end with the top zone +0.32 and +0.50 cone further over than dev, which also over-fires there); `g4f3b_*.csv`), weak small element hands off, CT noise 0.3 and 1.0 A rms unchanged; executor stack deepest path 3440 B unchanged, DRAM data 24866 and bss 63936 unchanged, httpd 4576 unchanged; page notice says the element is heating weakly. Not covered: kiln, real CT noise near the floor, simulated power-loss resume. Earlier text of this row: `docs/sim/G4FOLLOW_STUDY.md` sections 9 and 10. Option C (true follow) alone changes 34 of 420 fault rows, 12 better, 4 same, 18 worse, 11 newly over-fired (up to +6.26 cone). Section 10 (g4true) classified the 35 hand-off rows: all 34 fault rows are false-low readings on working elements (zone truly 22 to 192 C above its peers, current equal to the peers'); the one weak-element row is the only one with lower current (8.4 A against 14.0 A). Recommended eligibility: own on-current at most 0.85 of the live peers' mean on-current, both at least 1.5 A, else today's fault; measured on all sets: 420 fault rows 0 changed, 36 dead 0, 84 weak 1 changed (better, DONE), 160 healthy 0; 0 worse, 0 newly over-fired. Reading-shape rules and ratio caps do not reach 0 worse with the weak row kept. One-zone kiln: no peer, fault unchanged (unit test; no sim row). Production to-do (stack 3440/3440 B, per-zone live current mean, `sizeof(profile_exec_status_t)` 1808, power-loss resume, page notice) in section 10.7. Not landed. |
| M | **G4FOLLOW-WIZ (built on dev, host-tested only, not on the kiln):** step 7 of the wizard asks how the heater power is split between the heating zones (same / different / do not know; none asked with one heating zone) and stores `coil_power_w` per heating zone, so rule E can use the normalised comparison on wizard-set kilns. With no answer chosen nothing is written. |
| H | **PICOPWR (done in source 2026-12-24, host-tested, not kiln-verified; a kiln needs a Pico update):** SaftyFW `p_avg_w`, `p_total_w` and `energy_wh` now integrate the amps that really flowed (decay tail and sub-threshold offset removed) instead of V x `i_conducting_a` x `conduction_fraction`; the old figure read a cycling heater about 6 to 38 percent low depending on load (about 13 percent over the owner's 7 h run, host-modelled from the kiln log with relay-on samples as truth; not kiln-verified). Safety fields unchanged, wire format unchanged, ESP `run_energy` unchanged (comment only). Host test `test_current_sense_energy.c`. Detail: `docs/KNOWN_ISSUES.md` PICOPWR. | `firmware/SaftyFW/docs/CURRENT_SENSE.md` 3b |
| H | **LINKSIL (built 2026-12-28, host-tested, not bench-run; needs an ESP and a Pico update, then a bench Pico reset of about 2.3 s during a heat-off hold):** a Pico-to-ESP quiet under 30 s no longer trips S6a (H2); the ESP learns the Pico settings checksum after every commit and re-reads an unconfirmed save (M2); staged Pico values are discarded when the ESP gives up or a save begins (M3); Clear Trip with the E-stop pressed, a version mismatch, an E-stop during another trip and an uncommissioned Pico are named (L5 to L8). Pending: bench check of the 2250 ms Pico restart and a real kiln run. | `docs/KNOWN_ISSUES.md` LINKSIL |
| H | **ATSWING-REV:** relay phase reversal check (zone reading must reverse after each relay flip) to recover detection of a drifting stalled reading above 1100 C (`docs/sim/ATHIGH_STUDY.md` section 9.5). |
| M | **RLDEAD-GAP (RLDEAD built 2026-12-29, host-simulated, not kiln-verified; `docs/sim/G1SLOW_STUDY.md` section 13.6, data `docs/sim/data/rldead/`):** a dead element in the relay phase now ends the autotune with no result and the zone named (its reading keeps falling over the last four cycles, or no current with the relay on). Open: without a current sensor an element that dies in the last cycle, or whose zone settled again before the fit cycles, still ends DONE; the stored numbers there are the healthy ones or within 7 percent of them, but the user is not told. No rule proposed: the next firing's guards name the zone. Also open, without a sensor: one late thermocouple step (last cycle or two) still costs the run; idea to measure: offer the Quick result of the hold, which was measured before the fall, with the zone named. |
| M | **STALLEND (BUILT 2026-12-26; host-simulated, not kiln-verified; docs/sim/STALLEND_STUDY.md, data `docs/sim/data/stallend/`):** a ramp held by the ramp lock at full duty (window mean 0.90) with no zone rising 2 C in 3 h and the setpoint over 15 C above finishes short (dead element or weak kiln, per-zone sensors) when the firing would still need more than 100 h of heat work at the window's rate, or when every zone already has the heat work of its cone (own reason, text and LCD line: the cone was reached, the peak was not; before the fix such a kiln over-fired for ever). The 100 h is a choice (about four days at full power), not a gap in the data: it ends 6 of 104 healthy rows (cone 10, high bracket) and slow-but-finishing kilns (cone 04 at 70 % power, cone 6 at 82 % and below, cone 10 high bracket at full power, which the rule-off firing finishes in 4 to 7 days). The window restarts on pause and resume and on a live edit of the plan. **With `continue_on_zone_trip` on the rule ends nothing.** Open: (a) real slow-kiln check of the 2 C / 3 h / 100 h limits; (b) LCD lines host-tested as text only; (c) no-sensor and shared-sensor dead zones still fault in guard 1 at about 16 h; (d) the 6 h no-heat-work-figure path has unit tests only; (e) the tighter alternative (end at 98 % of the goal without the flat window) was measured and not adopted: it fires on no healthy row and ends no H1 row earlier. |
| M | **G4CLIMB (BUILT 2026-12-25 in the host simulation, commit on the worktree branch, not kiln-verified; remaining): a weak kiln at its plateau at full duty now finishes short instead of faulting** (`docs/sim/G4FOLLOW_STUDY.md` section 12.5, `drivers/control/profile_executor_plateau.h`, reason `plateau_end`). Guard 4 with or without a current sensor, guard 1 only with a live current sensor showing current in the last 3 relay-on seconds; 300 firings: 81 faults became finished short (60 guard 4, 21 guard 1 on the one-zone kiln with a sensor), 0 finished rows changed, no end time moved, 80 autotunes identical, 128 injected faults: only the noisy stuck thermocouple on sensor kilns (and 4 rows whose injection never happened) changed. **Remaining:** (1) owner question: guard 1 on a kiln WITHOUT a current sensor still faults a plateau (109 of the 300 rows are exactly these); a dead element at the plateau cannot be told from the plateau there; (2) repeat the 300 + 128 rows on the owner-kiln model once it is refitted above 600 C; (3) a noisy stuck thermocouple during a flat hold, or a slide that has run only a few minutes with a J7 still within 35 C, can read like a plateau (accepted, the notice warns about a low-reading thermocouple). Review fixes 2026-12-26 (`docs/sim/G4FOLLOW_STUDY.md` 12.6): a fitted sensor reading 0 A all run stays a fault, the safety thermocouple testifies against a plateau end, on/off and monitor-only peers are skipped, finished-short line on the LCD home page. |
| M | **G4FOLLOW (parked 2026-12-24, owner decision pending): follow another zone on a guard 4 drift trip of a zone at full power and not climbing?** `docs/sim/G4FOLLOW_STUDY.md` (section 9, g4opt 2026-12-24). Not landed; dev still faults. Measured with real per-zone models on 420 fault rows, 36 dead-element rows, 84 weak-element rows and 160 healthy rows. B (zone heat off, others carry on): 34 of 420 rows change, 19 better, 15 same, 0 worse, no zone further from plan, 18 end DONE and 16 later fault, 0 healthy rows change. C (true follow with the autotune models): 34 rows change, 12 better, 4 same, 18 worse, 11 rows with a newly over-fired zone (up to +6.26 cone, 1296 C), 33 DONE; the follow ratio does not hold a healthy zone within a few degrees (40 to 94 C). K4 open, dead element, welded relay and frozen rows never hand off. One of 84 weak-element rows hands off (C better there). Recommendation: B over C; A if the owner will not accept a long run on an unexplained zone. Decision is the owner's. |
| H | **ATSWING-REV:** built (2026-12-24, host-simulated, not kiln-verified; second build, the first per-half test ended healthy slow-zone runs): relay response check in `autotune_engine_allzones_relay.c` (`az_rl_phase`, `az_rl_resp_amp`): a zone with no response at the relay period in three relay cycles in a row is ended as a swing trip is; armed above 1000 C only. 156 of 156 drift rows at 1200 and 1220 C (drift starting at 300 and 900 s into the relay) end at noise 0.3 and 1.0 (dev accepted 98 and 133); drift starting at 1500 s is accepted in 9 of 18 rows and at 1800 s in 18 of 18, as on dev (best effort); 0 of 2640 healthy lag rows and 0 grid cells differ from dev; one-zone kiln unchanged. `docs/sim/ATHIGH_STUDY.md` section 11. Open: no real-kiln run (sims about 3x too fast), drift at 1000 C and below and in a one-zone kiln as on dev, single-zone relay path in `autotune_engine.c` not changed. |
| H | **ATPLAN (A reworked as atplan3, B parked):** planned lowering at the checkpoint only instead of a stop (owner ruling 2026-12-23; flag `T_TEST_PLANNED`; CP_CLEARED removed; plan estimate anchored to the origin estimate; margin 0.5 h kept; aborted planned run shows no level; main page sentence). The e3q pooling is done: planned runs stay in the gated pools; three ruled bounds for `size_6h_3z@fitfail` and the coverage pin 18 (ATQUICK-SLOW below). Results in `docs/sim/ATLOW_STUDY.md` section 11. Part B (45 min dwell floor) stays parked. |
| H | **ATQUICK-SLOW (slow-kiln part improved 2026-12-24 by atrelayl2, host-simulated, not kiln-verified; `docs/sim/ATLOW_STUDY.md` sections 13 and 13.9):** the dwell-only model dead time is now scaled like ATTIME (ATRELAY-L), which improves the `size_6h_3z` fit-failed settle (settle excess 5267 s to -590 s for planned seed 4 at 5 seeds; the unplanned control at 981 C: 5270 s to 422 s, settle 4656 to 5634 s on all 5 seeds, but it now undershoots up to 0.97 C; its three ruled `size_6h_3z@fitfail` bounds of 2026-12-24 are removed, as are 34 others) and `size_3h_3z` (5493 to 867 s at 5 seeds, 3463 s at 10 seeds). What remains: the small fast presets still overshoot (`size_20min_1z` over excess 3.43 C, `small_tau30_pwr0p7` 6.30 C) and `size_20min_1z` settles about an hour later (7547 s excess); five gates were re-pinned with ruling C-2026-12-24b (`big_coupling_strong@fitfail e3y_cone_over` 0.5321, `big_coupling_vstrong@fitfail e3y_cone_over` 0.4818, `size_20min_1z@fitfail e3y_settle_excess` 9056.4, `small_tau30_pwr0p7@fitfail e3y_p2p_excess` 1.9182, `small_tau60_pwr0p7@fitfail e3y_mean_lo_abs` 1.2079); they need an engine answer, not a looser bound. Changing Ti (0.2 tau) or the gain scale (0.15) is worse. Original finding: fit-failed (dwell-only, quick) gains at a low test level on a very slow kiln settle about twice as slowly as the oracle (`size_6h_3z`: stated 981 C with no plan, 4 of 5 seeds settle 9625 to 10465 s against about 5000 to 5500 s, run 1 to 4.6 C high with a peak up to 6.5 C, cone excess +0.18; planned to 981 C, seed 4 only). In production this plant at about 980 C is reached only through a plan, so the plan newly exposes the owner to these gains when a relay fit fails. Bounds ruled 2026-12-24 (ATLOW_STUDY section 11, e3q outcome). Follow-up: flag fit-failed results on very slow kilns as lower accuracy, planned or not. |
| M | **CPHOLD (study 2026-12-26, prototype only, host-simulated plus a replay of the real 52 min hold; `docs/sim/CPHOLD_STUDY.md`, data `docs/sim/data/cphold/`):** owner request to make the checkpoint hold depend on what the kiln does and shorten it. Real hold replayed through `aaz_exp_fit`: the logged commanded duty converges at minute 33 (2 %) or 27 (5 %), the real engine ran 52 min; an emulated delivered series (1/60 on-tick quantisation, the middle zone's 2 % is 0.004) reproduces it, unproven because the delivered series was not read. u_cp must be right to about +-0.02 (the `MISMATCH` flag, Ti 20 % at +-0.05, T_test 5 to 28 C at +-0.05 to +-0.10). Eight candidates on 26 e3q presets x 5 seeds and the ownerkiln plant (4 brackets, sensors on and off, 2 levels, one-zone): every rule that ends a hold earlier than the 20 min minimum or on a looser fit saves 1 to 16 min but ends holds at 15 to 17 min with u_inf wrong by up to 0.29 and makes rows worse (`size_6h_3z` seed 2 refused, `big_underpowered_top`, `big_dead_time_x2`, ownerkiln default level asrun and high refused). Ruling 2026-12-25: keep today's checkpoint rule; candidate 7 (the same test on the commanded duty, accepted only when the delivered fit agrees within 0.02; 0 rows worse in the sims, 0 min saved simulated, up to 19 min on the real replay, unproven; size S; its patch text moves 9 existing prestart checks) waits for the delivered hold series of the real run (read it from the status trace and replay it with `cp_replay`); NOT shipped. Dwell (Q4, measured only): 65 % of runs end at the 90 min plan minimum, mean 17 min above it; the nominal ownerkiln settle at T_test takes 2.9 to 3.7 h, longer than the hold. Expected minutes saved: 0 simulated, up to 19 real. **Real hold replayed on the decoded delivered series 2026-12-26 (`docs/sim/ATSETTLE_REPLAY.md` section 4):** the fitted hold duty is within 5 / 2 / 1 % of its final value from minute 30 to 37 / 39 to 43 / 44 to 46 and within 0.02 duty from minute 29 to 35; a lag-within-0.02-duty rule would have stopped at minute 37 (15 min saved, u_cp +0.011 to +0.017, inside the plan's +-0.02); my port of the 2 % rule does not reproduce the device's stop on the middle zone (0.0061 against 0.0044 at 51 min), unresolved. **Ruling 2026-12-26: today's rule stays;** 15 min is not worth a hold duty that is always too high. |
| M | **LOWHOLD-MINON (measured 2026-12-25, host-simulated, not kiln-verified, no production change; `docs/sim/LOWHOLD_MINON_STUDY.md`):** at 90 and 120 C holds the duty (0.025, 0.036) asks 1.5 to 2.2 s per 60 s window, so the 10 s minimum fires a pulse every 400 s; the peak above the level falls from 14.0 / 17.7 C (small kiln), 7.7 / 7.4 C (90 minute three-zone), 9.6 / 9.2 C (bare three-zone) at 10 s to 4.7 / 4.9, 1.7 / 1.4, 2.9 / 2.7 C at 2 s; large and tube-thermocouple kilns gain at most 1.7 C; cone and end time unchanged; a candled bisque costs +20 to +40 % relay edges at 2 s (small kiln 317 to 445 per zone per firing). At 2 s and 1 s `sim_realexec` changes three weak-zone rows between fault and finish and the finish-short row (the study lists them). The setup wizard already asks the relay type per zone, so no new question is needed. Remaining: re-rule the changed `sim_realexec` rows, rerun `sim_at_e3q` / `sim_autotune_m1` / `sim_tube_study` at 2 s and 1 s, `ownerkiln` with stored gains (shorter minimum made its hold worse with bootstrap gains), then (owner call) a per-relay-type floor and a new-setup default of 2 s for SSR, 10 s for contactor and mercury; existing kilns never changed. Docs: [LOWHOLD_MINON_STUDY](docs/sim/LOWHOLD_MINON_STUDY.md), [LOWDUTY_STUDY](docs/sim/LOWDUTY_STUDY.md) Follow-ups. Status: measured, decision open. |
| M | **LOWHOLD-ENTRY:** measured (2026-12-25); real executor, 6 replicates: tube plants overshoot a 90 or 120 C hold 0.9 to 2 C at 60 C/h and 4 to 12 C at 150 C/h (ownerkiln 3-zone: mid zone already 12.6 C over before the corner); setpoint easing of the last 5 to 10 C (R1, scratch patch) cuts the 150 C/h case (stock 4.0 to 1.2) for +10 to 17 min, harms 60 C/h one-zone; integral bleed (R2) does nothing in the real executor. Ruling 2026-12-25: easing and bleed are not built (no gain at the usual 60 C/h, easing leaves the one-zone plant 3 to 6 C low). Measured, **LOWTEMP-FF** (2026-12-25): the excess is the feed-forward CLIMB term, about twice what the ownerkiln 3-zone plant needs at 20 to 90 C (hold part under-delivers; neighbours add about 1 C; 90 to 95 percent of the peak is stored before the corner); fixes A (temperature shape) and B (predicted-overshoot cut) remove it on the two 3-zone plants but add 2 to 10 C on the stock, fast and slow tube plants at 100 to 150 C/h, C (learned) fails the same way, so none is built; user advice: ramp into a hold of 120 C or lower at 60 C/h or slower (all plants under 2.5 C). Ruling 2026-12-25: no control change and no automatic cap (a cap would change a profile the user wrote). The web profile editor now shows a hint when a ramp faster than 60 C/h ends in a hold of 120 C or lower. The LCD profile builder's review page shows the same hint (LOWTEMP-HINT, `ui_pbs_lowhold_hint`; at most 3 wrapped lines, 240 of 267 px). Docs: [LOWHOLD_ENTRY_STUDY](docs/sim/LOWHOLD_ENTRY_STUDY.md), [LOWTEMP_FF_STUDY](docs/sim/LOWTEMP_FF_STUDY.md), [LOWDUTY_STUDY](docs/sim/LOWDUTY_STUDY.md) Follow-ups. Status: measured, no control change. |
| L | **FINSHORT-SENS:** weak-kiln finish-short end moves -7 % to +12 % and cone by 0.5 under seconds of on-time difference (ramp lock toggling, lead back-off, G4LEAD) Docs: [LOWDUTY_STUDY](docs/sim/LOWDUTY_STUDY.md) Follow-ups. Status: open. |
| M | **G1QUICK (300 C part fixed 2026-12-25 by the G1QUICK-M4 probe, priority lowered from H to M because the 300 C rows were what made it HIGH):** the 1150 C row (last ramp to 1200 C, reading frozen 50 C below the hold setpoint) still detects a blind thermocouple late with a QUICK result (1771..1984 s, 1229..1246 C true; nominal gains 806..2037 s); pinned in `sim_tube_study` part g1quick. Also open: small fast kilns with their own FULL result detect late (G1QUICK-M2); the tube-study `cones` part ignores `KILN_ONEZONE`. Pending: target-build check of the probe state (+88 B per zone state (452 B), +8 B input, `.bss`, stack of `g1_probe_tick`; round 4 sub-rail conversion needs a proven-alive zone; round 5: the probe judges in its own window and never discards guard 1's, ends at defer / finish_short / load cap / two windows; the history event for a probe is not built, it needs a new persisted code and a status carrier), the ownerkiln CT-on cone move (+0.19, over the 0.1 limit; coordinator decides), and the one-zone model-hold-2.0 row that ends 0.78 cone short (not 0.53). Round 6 (2026-12-25, section 14b): probe window seeded at the rail, guard 1's window/gate and guard 4's idle clock fed the PID duty during a probe (`g1_pid_duty`), a probe's end keeps guard 1's window, finish-short latch reads the PID duty; false trips on 14000 healthy weak direct firings 9 to 0, no stuck case later than dev. A healthy aged or weak kiln DOES probe (ownerkiln x0.92: 3 probes, cone up to 0.08), and in 3 of 16 weak three-zone rows a finish-short run becomes a guard 4 fault (3 the other way): open, coordinator decides (`data/g1quick/m4/round6/weak_rows.csv`). | `docs/sim/G1QUICK_STUDY.md` sections 14 and 14a, `docs/KNOWN_ISSUES.md` |
| L | **G1PROBE-EVENT:** a history event when a below-rail probe runs (start and end, with the zone); needs a new persisted event code (`event_log.h`, `telemetry_format`, the PC decoder and their tests) and its web, LCD and PC mirrors; the single `ESP_LOGW` per probe start is all there is today. Not built (round 5 and 6 of G1QUICK-M4). | `docs/sim/G1QUICK_STUDY.md` 14a, 14b |
| H | **HWINDOW (heater window against kiln speed and relay kind; measured and recommended 2026-12-24, nothing built, host-simulated, not kiln-verified; `docs/sim/HWINDOW_STUDY.md`):** owner asked whether 60 s is too short for big kilns (element wear). Answer: for mechanical relays and contactors yes (operations halve per doubling: about 1000 to 1400 per zone per cone 6 firing at 60 s, the live log runs at one pulse per window), for element wire no evidence (argued model: swing 20 to 115 K per cycle against about 1200 K per cold start), for the owner's `ssr` zone relays no wear question, 30 s (allowed today) halves tip ripple (2.7 to 1.5 C rms) with the same cone error. Windows under 30 s gain nothing; 120 s works (ripple x2.4 on the fast plant, near none on a 3x slower one); 180 s and 300 s fault (guard 3 false trips on the rows opened, mechanism not traced). Rule proposed in section 5 (window from k_dc/tau and relay type, 30 to 60 s for SSR, 60 to 120 s mechanical). Not measured: one-zone kiln, all-zones autotune with another window, Pico S14/S15, real contactor and wire data. Open: guard 3 at long windows, build of the rule (no new storage). |
| H | **HWINDOW-G3 (a heater window above 60 s faulted a healthy kiln; candidate B BUILT 2026-12-24, host-simulated, not kiln-verified; `docs/sim/HWINDOW_STUDY.md` sections 7 and 9):** the largest accepted and used heater window is now 60 s. Load limit stays 600 s (`ZONE_HEATER_WINDOW_MS_LOAD_MAX`, a stored longer window still loads), use limit 60 s (`ZONE_HEATER_WINDOW_MS_USE_MAX`, `zones_config_accessors.h`); `zones_config_get_heater_cfg` clamps at use and cuts min on/off to window/3 when it clamps; HTTP, wizard, setter and presets refuse above 60 s ("Heater window must be between 30 and 60 seconds"); a restore of an older backup keeps the stored value (clamped at use); the zones page shows a note and `/api/zones` serves `heater_window_ms_max`. The backup export reads the clamped getter, so a stored 180 s / 30 s exports as 60 s / 20 s (the backup carries the values the kiln uses). With 60 s / 20 s a duty below one third does not fire in a window (smallest firing duty 0.167 to 0.333 at 180 s / 30 s); a stored min on above 20 s becomes 20 s. Healthy 30 to 60 s rows byte-identical. Longer windows only come back with a control fix (candidate A alone does not clear guard 2/1/5 limit cycles). | **Built, host-simulated** | study section 8 |
| H | **HWINDOW-CTL (can a control change make a heater window above 60 s safe; measured 2026-12-24, nothing built, host-simulated, not kiln-verified; `docs/sim/HWINDOW_STUDY.md` section 8):** early off (C1), early off plus extend (C2), guard 3 on the commanded relay (C3, identical to C1) and gain scaling (C4) measured on 72 rows per window for 30 to 240 s plus a 720-row dense scan 65 to 150 s. No candidate gives 0 failures: nominal fast plant fails 14 to 25 of 180 dense rows for dev, C1, C2 and C4 alike (guard 2 limit cycle from the half-window delay); C1 and C2 remove the guard 3 false trips at 180 and 240 s and keep weld detection at every window, but change 30 and 60 s rows. Recommendation: keep the 60 s limit; the owner's kiln (6 to 7 C/min cold) passes nothing above 60 s in any evidence. | **open: decision** |
| M | **COST (firing cost estimate from a time-of-use rate schedule; owner request 2026-12-24):** package sequence: **e1** run energy accounting (kiln counts the energy of a run in 15 minute buckets relative to the run start, 48 h, from the Pico Frame E energy counter when valid and trusted, else nameplate x relay state; accuracy limits: measured needs a calibrated current sensor on every heating zone, power uses the configured nominal mains voltage (a supply 5 percent off gives about 5 percent error), the estimate uses nameplate and relay state, the Pico counter integrates a 120 s moving average, so it lags and the last ~60 s of a run is never counted (about 0.3 percent) while up to ~60 s of whatever ran just before a run start is credited to the new run; the plausibility net switches to the estimate only for a dead sensor (measured under 10 percent of the estimate over a 2 minute window, back at 30 percent), between 10 and 100 percent the measurement is always kept, and a nameplate more than 10 times too high with a working sensor is the one case that still switches (operator text for flags: MEASURED_LOW = "the current sensors read almost nothing while the heaters were on: check the current sensors, or the kiln power setting", MEASURED_HIGH = "measured energy is well above the kiln power setting: check the kiln power setting"), `run_start_epoch` is not corrected if the clock steps; run = executor run or autotune session; `persist/run_energy.c`, fed once a second by the telemetry task; **built, host-tested, not kiln-verified**; served by e2 below; no page change yet); **r1** rate schedule store and API (**built, host-tested, not kiln-verified**: record `energy_rates.dat` on the cfg partition, `GET /api/rates` OPEN, `POST /api/rates` ADMIN, backup key `energy_rates`; `docs/ENERGY_RATES.md`); **e2** serve the buckets (**built, host-tested, not kiln-verified**: `GET /api/run_energy` OPEN, read only, `drivers/http/run_energy_http.c`; run_energy keeps `ended_ago_s`; `max_uri_handlers` 190 -> 200; `docs/ENERGY_RATES.md` section "Energy buckets"); **r2** rate editor page (**built, host-tested, not kiln-verified**: `/settings/rates`, admin page, import/export as JSON, recovery button for a damaged rate file, `kcRatePriceAt`/`kcRateSegments` in `app.js`, SDG&E TOU-DR1 example with the 2026-08-01 prices in `docs/ENERGY_RATES.md`); **d1 follow-up (open): an open remaining-time field for the autotune relay phase and single-zone autotune, so the cost card can show an estimate there (needs firmware);** **d1** dashboard cost card (**built, host-tested, reviewed twice (Opus), landed 2026-12-24; not yet seen on the kiln or in a real browser**; `main_page.html`, `kcRunCost` in `app.js`; section "Dashboard cost card" in `docs/ENERGY_RATES.md`; original spec: shown logged out; flag texts above; uses `kcRateSegments` to split a bucket at a rate change; uses the device time zone `time_tz` when set; hides the below-nameplate note in the first 15 minutes of a run; in a relay/vent/fan step the estimated total uses the run's average power, not the heat-off last two buckets, while the remaining time is the plan's `profile_plan_remaining.h` figure). Details: `firmware/KilnFW/docs/SAFETY_LINK.md` section "Run energy accounting (COST e1)". | `docs/ENERGY_RATES.md` |
| H | **atrelay, 2026-12-23 (owner decision "show it, I choose to save"; host tests, sim measured, target build; not bench-verified):** an all-zones autotune result whose only blockers are relay skipped or relay time, with the dwell done and soaked, is shown with a note and saved only when the operator presses Accept (never automatic; status field `az_save_on_request`, server re-check, persisted across reboot). Main sim grid, 108 rows: 77 accepted before, 7 more saveable, 24 still blocked; 5 of the 7 within 0.35 cone at cone 6. Still blocked and an open owner question: results that also carry a budget-lowered test (3 rows). | `docs/sim/ATLOW_STUDY.md` section 12 |
| M | **ATWIN-R (all-zones autotune at short heater windows, measured 2026-12-28, host sim; the start text is built, the cause is not):** at 30/10, 45/10 and 60/20 the autotune ends DONE but often not saveable (small and load-heavy plants refused or on request only; the 3-zone `big_uncoupled` at 30/10 ends at the relay limit). Probable cause `autotune_engine_allzones_relay.c` (the relay limit band scales with the window); find it, then re-measure the matrix of `case_atwin_timing` and the review's plants. Pending: the cause and a fix that does not change the heater window settings. |
| M | **ATWIN-L2 (all-zones autotune and a thermocouple dropout over 15 s; measured 2026-12-28, host sim; the LCD notice is built (it stays hidden once a later firing starts), the pause is not):** a dropout longer than the 15 s hold (`TC_HOLD_S`) ends an all-zones autotune after 3 invalid readings (`AZ_SENSOR_INVALID_TICKS`); the LCD Home now says "Autotune ended: <reason>" until the next run (an operator Stop gives no notice). Pausing the test for up to 60 s and going on was measured, not built. Largest 60 s change of any tuned zone's reading per phase (presets size_20min_1z and big_uncoupled, windows 30 to 60 s): hold 3.4 to 7.0 C, climb 3.6 to 9.0 C, settle 2.2 to 7.2 C, dwell 1.4 to 5.7 C, relay phase 4.8 to 16.4 C (one relay half cycle swings that much). Each fit store (ramp/hold bins, the relay cycle, the dwell window) needs its own discard rule for the gap and the executor schedule keeps running through it (it needs a schedule hold), so it is not small. Candidate: pause up to 60 s outside the relay phase only (under 10 C of movement), discard the open fit window, resume; in the relay phase keep today's end. Owner rule: a momentary drop never faults the kiln (the autotune ends without a fault, nothing is saved). |
| M | **ATFIRSTHEAT (measured 2026-12-24, host sim only, no production change; `docs/sim/ATFIRSTHEAT_STUDY.md`):** the real autotune of 2026-12-24 waited 476 to 581 s before the first heater current (duty below the 10 s / 60 s minimum pulse renders as no pulse, `heater_output.c:105-108`; duty then sits at the 0.17 cold cap until k' exists, 898 s). The sim reproduces it (421 s, cap lifts at 900 s). The wait costs about 7 min of first heat and at most 3 min of the run. Candidates carry-over (bring-up only or everywhere) and a floor pulse until the first response all make small kilns abort in the e3q presets (also ones that complete today, also with WIZSIZE entered); a candle ramp of 150 C/h saves 19 min but worsens small-kiln results. Status: no change recommended; open owner question: faster candle ramp for known-large kilns, or a start-text note. |
| S | **WEBGRAPH (owner 2026-12-26, "the graph always shows the whole firing"): built on the COOLING branch, reviewed four times.** Pending: a look at the dashboard graph on the real panel after the next kiln update (pictures from the test data: `C:\wt\webgraph_shots`). Format and rules: docs/WEB_STATUS_KEYS.md, test `test_webgraph_ui.js`. |
| S | **LCD-GRAPH (owner 2026-12-25, built, host-tested and target-built, not yet seen on a panel):** the LCD run graph shows two curves, the kiln average (thick, solid) and the plan (thin, dashed: the setpoint really commanded so far, then the plan still to come), plus the current-position dot; the time axis is h:mm, the progress line has hours and minutes and a 12-hour finish time. To check on the panel after the next kiln update: legend, time row, bottom temperature label, dashes. LCDIDLE (owner 2026-12-26, built, host-tested, not yet seen on a panel): the graph always shows the WHOLE firing from 0:00, however long (a 720-point log in PSRAM, halved with the interval doubled when full; cleared at a firing's or autotune's start; the kiln curve follows the cooling after the end until below 60 C, then the finished firing stays until the next start; with no firing since the restart, the live kiln average since the restart, 100 F minimum span). Review fixes: the log starts inside profile_executor_run() under the lock (a refused start keeps the last firing's curve), the curve averages the run's active non-faulted zones (kept for the cooling), a single-zone autotune starts an epoch, a sample every 30 s with the largest per slot, the feed uses the control tick's own reading, one round-step axis with a hold for the run and after views (starts at 0 above freezing), the legend moves top right on a cooled firing, the newest point is the live average. To see on a panel: a run past 6 h (halving), the relay phase of an autotune, idle after a run, idle after a restart. Web dashboard graph (history.csv, 640 samples) still loses the start of a run longer than 5 h 20 min: open. Before the next kiln update: read out the old firing-scorer counters once with the firmware now on the kiln (36 bytes, kiln_nvs namespace `shadow_tune`, key `sdwblob`: firings scored, accepted, rejected), since the first boot after the update erases them (docs/ADAPTIVE_FUZZY_EVALUATION.md). |
| L | **ATCANDLE (rule H1a, on the owner's kiln since 2026-12-25; `docs/sim/ATCANDLE_STUDY.md` sections 7 and 10):** the 120 C hold ended 45 min after the setpoint arrived, 118 min into the run (157 min with the fixed hour). Leaving at once, as soon as each zone has arrived, or 10 min after that was measured and not adopted: large coupled presets overshoot more. Open: the zones hunt by about 2 C at the minimum on-time, which delays the settle rule; a rule that averages over whole heater windows could end the hold 10 to 20 min sooner with the zones equally settled. |
| M | **ATSWING (package atswing2, built 2026-12-24, host-simulated, not kiln-verified; `docs/sim/ATCANDLE_STUDY.md` section 8):** the all-zones relay swing bar is 0.3 x h (floor 0.1 C) at every test temperature and the relay response check is armed at every level, so a healthy kiln with a slow bottom zone is no longer aborted (dev ended 7 of 11 healthy matrix rows); 64 more healthy rows (one-zone plant, 910 and 1000 C, both hold modes) all finish. Accepted cost: drift faults in the relay can end up to about 18 minutes later with a true peak up to 7 C higher (limit 10 C). Pins in `sim_tube_study` (healthy and drift rows). No `AZ_PERSIST_LAYOUT_FP` change. |
| L | **WZNOTE (weak-zone release notice, built 2026-12-24, host-tested; page text not seen on a kiln):** a time-cap release now says each released zone's shortfall at release in degrees and its own wait (`weak_release.short_c`, `held_min_z`). Follow-up: the LCD shows nothing for a weak-zone release; add a one-line LCD notice (out of scope here). |
| M | **ATPLAN-SOAK (study 2026-12-26, host sim only, nothing built; `docs/sim/ATPLAN_SOAK_STUDY.md`):** on ownerkiln2 the stated cone 6 / cone 10 run is lowered by the climb detector (HR_FIRED), not by the plan, to 982 / 1025 C after a 1 h climb from a 927 / 973 C checkpoint, and ends at 4 h not soaked; a lower checkpoint (A), a soak condition before the hold clock (B) and the test at the checkpoint temperature (C) give 0 of 8 results, because the middle zone creeps (-15 to -19 percent per 2 h) at every level in the sim. The second chance refuses every check (correct); the explicit 981 C run accepts its 90 min stop at a middle trend of -19 percent per 2 h (K_mid at least 17 percent low, cone +0.12). Open: the sim middle zone is probably slower than the real kiln; needs the plant, not the engine. **Plant refitted 2026-12-26 (OKREFIT3, `ownerkiln3`, variant 5, `docs/sim/OWNERKILN3_MODEL.md`):** the whole cooldown is in the fit and the wall mass drops out; the middle zone's dwell creep falls to -6 to -15 percent per 2 h (60 to 180 min; the log settles after 2 h), so about half of it was the plant. On the dev-tip engine ownerkiln3 does not accept the explicit 981 C run (settle 3.9 h, dwell at 12.9 h, not soaked at 16 h; low bracket accepts, high none); repeat this study on variant 5 with its patched engine before any decision. **Repeated on the dev tip and ownerkiln3 (AT_OWNERKILN3, 2026-12-26, `docs/sim/AT_OWNERKILN3_STUDY.md`):** the stated cone 6 / 8 / 10 runs are lowered by the climb detector to 938 to 987 / 959 to 964 / 982 to 984 C (HR_FIRED, not the plan), the middle zone's last-hour trend is -4 to -15 percent per 2 h at every check to 4 h (not -15 to -19), and 63 of 99 rows end saveable (45 on request, 18 automatic at cone 022 / 018), 36 refused at the 4 h dwell maximum or the 16 h limit; a second-chance floor of 10 percent (or 3 rising to 12 percent) accepts 67 (61) of 81 rows with cone 04 errors unchanged (S-size prototype, section 4 of the study). Candidates (a) to (c) were not repeated. |
| M | **ATDWELL-A (built 2026-12-26, fix round 2026-12-26, real-log decode 2026-12-26; host-simulated, not kiln-verified; `docs/sim/ATDWELL2_STUDY.md` sections 8 to 10):** a second chance on the last 60 min after 120 min of hold, floor = least-squares slope of the window (3 % per 2 h). On the real run decoded to the engine's own series today's rule refuses 90 to 230 min (as the device did) and the second chance would have accepted at 130 min (hold duties 0.7988 / 0.3384 / 0.8390, K_i 1162 / 2743 / 1106 at the device's ambient against 1183 / 2725 / 1112 from the same log; the device's own final w_i is reproduced to 4 digits and the result build stores gains for all three zones, Kp 0.0191 / 0.0092 / 0.0189). The two e3q shifts are ruled (coordinator 2026-12-26: `asym_unc_toploss | K_i` 0.0535, `small_tau60_pwr1p5@fitfail | e3y_over_worst` 0.54). Open limits: a disturbed one-zone kiln keeps today's rule and its 4 h refusal; a slow creep (q 9 h or more) is accepted at quarter noise by the old rule in 2 to 9 of 40 runs and by the second chance in 31 to 35 of 40 (the second chance is the accepted decision), with the hold duty 21 to 27 % high; not kiln-verified. Not built: a 3 C entry rule and a commanded-duty second test (`docs/sim/ATOK2_STUDY.md` last section; the planned cone 6 level refuses because its dwell starts unsoaked 30 C above the checkpoint level, not a bug). |
| H | **PAUSEFIX (built 2026-12-26, review fixes 2026-12-26, host-simulated, not kiln-verified; `docs/sim/PAUSEG4_STUDY.md`):** a resume steps the shared setpoint back to the coldest driven zone when the pause cooled it past its band (a hold or a heat-holding blocking relay/IO segment climbs back at the last ramp rate, rate 0 at the lowest stored maximum ramp else 100 C/h; its timer waits; the too-hot reset is off during the climb), so a pause of 1 minute to 3 hours no longer trips guard 4 at +10 minutes; guard 4 is unchanged. Round 2 (review 2, 2026-12-26): the paused sample is every 1 s; a zone whose reading is under a 30 to 60 s old reference by more than 16 C + 12 C/min x its age (also tested while running) is left out and raises the reading-step notice after a 60 s pending wait (one zone: guard 4 at +10 min as before; slips spread over 5 minutes, 24 to 36 C a minute or slower, stay hidden, worst +3.01 cone on one zone at cone 04); a lid on all zones (falls 2 to 60 s apart), or a reading that rises 10 C in the pause and stays up 30 s, is not a slip; a second pause in the climb keeps climbing. Round 3 (review 3, 2026-12-26): marks survive later pauses and only a start clears them (47 of 48 one-zone second-pause and slip-while-running rows trip guard 4 at +10 min, the 48th finishes as without a pause); a spike of the contact does not clear a mark; zones that all fall within 2 s of each other are a common drop (marks kept, notice, guard 4 as before the package; a 3-zone lid with identical fall times and a 30 minute recovery is taken for it: 6 or 7 of 18 rows fault at +10 min); falls 3 s or more apart that never recover (all zones, 5 s apart) over-fire +1.2 to +5.5 cone (owner ruling: that is a lid); the allowance is 16 C (extra over-fire of a hidden -12 to -16 C slip: none against an unpaused firing); the plan helper climbs a rate-0 hold at the executor's own rate. Not done in the sim harness: the relay/IO two-pause rows (unit tests only). Released weak, ride-through and follow zones pull nothing. Pending: (1) a dead element after a resume is caught by guard 1 (median 32 min, up to 250 min) instead of at +10 min; owner decision whether a per-zone regain watch is wanted; (2) kiln check of a 5 minute pause at about 1000 C and the target-build run; (3) `size_6h_3z` shows about +1 cone swings after any perturbation (not caused by the pause); (4) three zones with a hidden slip of -10 to -12 C can finish 4 cones short or fault hours after the resume. | `docs/sim/PAUSEG4_STUDY.md` |
| M | **LEADBACK (study by another package; found in PAUSEFIX review 2, 2026-12-26):** the lead back-off (`wzr_low_c` update in `profile_executor_ramp_assist.c`) pulls a kiln at its power limit down when one zone reads 9 to 13 C low: the whole kiln cools, the reference follows it down and guard 4 trips or the firing finishes short; a pause only costs margin. Rows to include in that study: small slips of -9 to -13 C on three zones with a pause (`docs/sim/data/pauseg4/a_slip_small.csv`, `off_slip_small.csv`, `designB_slip_3z.csv`; cone 04 -9 C faults at +325 min, -11 C at +197 min with the pause). Candidate from the review: do not let the reference fall while the back-off is engaged. | `docs/sim/PAUSEG4_STUDY.md` |
| M | **INTEGRAL (built 2026-12-31, host-simulated, not kiln-verified; `docs/sim/PAUSEKEEP_STUDY.md` section 5):** after every pause the PID integral is given back at the resume (before: only for a kiln at its limit; not at the return of a sole thermocouple, study section 7), for a zone with reserve at most the hold duty 0.4 (T/1000)^1.5 (`exec_hold_duty_curve`, shared with the hot-start seed), a kiln at its limit unchanged. Measured on 450 grid + 224 gap + 108 + 64 Kp 0.02 + 60 repeated + 96 fault + 22 second-seed rows: no new fault, no-pause rows identical, `ok3_1z` cone 10 at 600 C 1 min -10.4 to -3.7, cone 04 at 600 C -0.55 to -0.21, peak-hold rows -0.3 to -0.04; three rows more than 0.1 cone worse, all toward the no-pause result (`ok3_1z` cone 6 600 C 1 min -0.16 against +0.01, cone 10 600 C 30 min -3.92 against -3.69, `ok2_1z` cone 04 600 C 30 min -0.71 against -0.51, no pause -0.18 / -3.95 / -0.69). Open: PAUSE1200 below; step back to reading + 10 C failed the gate (two guard 1 faults). | `docs/sim/PAUSEKEEP_STUDY.md` |
| M | **INTBAND (built 2026-12-28, round 3, host-simulated, not kiln-verified, `docs/sim/INTBAND_STUDY.md`):** a zone without a heating model keeps its PID integral below its range (`pid_cfg_t.keep_integral`): more than 25 C below the setpoint it is not cleared, within 15 C of that edge it follows the full output, more than 25 C above it is cleared, a resume keeps it. A 30 s pause at 800 C on c6h10 went from 17.4 h to 9.14 h. Round 3: below 800 C the kept integral and the level it follows are limited to (T / 800)^2 of full output (a low first hold no longer runs 20 to 33 C hot). With ARRGATE no matrix row ends over +0.35 cone. Open: the kiln check; a first hold at 90 C still overshoots by up to 84 C with bench gains and no model (same before). | `docs/sim/INTBAND_STUDY.md` |
| M | **HOLD-FAULTS (found in the HOLD60-COLD review, 2026-12-30, host simulation, the same without that change):** (1) mains sag: SAGCT built (guards 1 and 4 wait at most 25 min while the zones' own current shows the sag; host-simulated, not kiln-verified). Open: sags of 20 min or more, 60 percent and below, a third sag in one firing, and zones without a current sensor still fault; a 20 C thermocouple slip minutes after the power is back, or during a sag in the first 45 min of a hot start, can be missed (five rows, +1.0 to +1.3 cone, accepted, KNOWN_ISSUES); (2) `large_1z` cone 10 hold 120 at 1.1 power ends at +0.36 cone (LOW). | docs/sim/HOLD60_STUDY.md, docs/sim/SAGCT_STUDY.md |
| M | **PAUSE1200 (found in the INTBAND reviews, 2026-12-28, open; re-measured 2026-12-31, `docs/sim/PAUSEKEEP_STUDY.md`):** on dev the quoted rows are +0.24 (`large_3z` Kp 0.02, 30 min at 1198 C; 5 min at 1198 C with default gains +0.55) and +0.02 (`ok3_1z` 5 min at 1153 C); over-fire rows `large_3z` +0.55, `nom_3z` +0.24, `large_1z` +0.32 at 1153 to 1198 C are not an integral problem: no keep variant changes them (a step back to reading + 10 C lowers `large_3z` to +0.42 but adds two guard 1 faults). Open, no cure found. DROP1000 did not reproduce on dev, `docs/sim/TCDROP_STUDY.md`. | docs/KNOWN_ISSUES.md |
| H | **PLATEAU-KNIFE (found by INTBAND 2026-12-28, host-simulated, same class before):** a one-zone kiln at its power limit that still climbs 0.3 to 0.5 C per minute near 1100 C can be read as flat by the plateau end (reason 6) and finishes 7 cones short (`own2_1z` cone 6 with default gains, undisturbed, -7.26 at 10.1 h; `ok3_1z` after a 30 s pause at 400 C, -7.34). Before INTBAND the same kiln did so in 5 of 10 rows, after other events. A kiln that still climbs must go on. **Done 2026-12-28 (host-simulated, not landed): `plateau_goes_on` defers the ending while the kiln needs at most 12 h at its measured rate (12 h justified by the review table together with the heat-work stop, `docs/sim/G4SEED_STUDY.md` 8.2 and 9), and ends at once, finished short, when the zone has the cone's heat work (G4SAG-R1: healthy neighbours no longer over-fire); knife rows -7 -> +0.12 cone; the finish time and the cost estimate follow the measured climb during the deferral; see `docs/sim/G4SEED_STUDY.md` sections 8 and 9.** The COST row must take its energy and time from `profile_plan_remaining_slow` while `profile_executor_get_defer_estimate` answers. | `docs/sim/INTBAND_STUDY.md` sections 4 and 9 |
| M | **LEADCAP-SLOW (found by INTBAND 2026-12-28, host-simulated):** on a kiln slower than its plan (`brtf6slow`) the lead cap ends the heating (end reason 2) with the bottom zone 0.86 cone short (-0.86/-0.38/-0.70 at 7.18 h); dev spent 3 h more in the ramp lock at part power and ended 0.43 short. Decide whether the cap may end the heating that far short. | `docs/sim/INTBAND_STUDY.md` section 5 |
| M | **G1-SLIDE (G1FRAME review 1, 2026-12-28, open, host-simulated):** a zone thermocouple that slides out at 1 C/min during a climb is not reliably found on `large_3z` (from 200 C, noise 3 C peak to peak, no current sensors): 4 of 6 seeds up to 4.5 h later than before G1FRAME, zone up to 291 C over; from 600 C no version finds it. Guard 1 only found it when a window happened to close on a trough. Needs its own rule: the zone asks for ever more duty than its neighbours and its own earlier need at that temperature while its reading lags. | G1FRAME review 1 |
| L | **G1-OWNERR (found by the cooling fix review 2, 2026-12-28, open, host-simulated):** guard 1's own error compares the raw reading with a setpoint meant for the corrected one: a zone at its setpoint with +8 or +12 C reads that much behind and faults (`ok3_3z`, default gains, one zone at 90 % power, 11 h). The plain fix (corrected error) hides a dead element at +20 C (guard 4 no longer finds it at 27657 s), loses a dead element without current sensors at -8 C, and ends a one-zone kiln at 80 % power 84 C short, so it was not taken. Needs a form in which neither frame hides a fault. | the cooling fix review 2 |
| L | **OFFSET-RANGE (open, warning built):** calibration offsets beyond about 25 C end healthy firings with a fault although settings accept -50 to +50 (healthy rows ended by a fault: -30 6 of 48, -40 33 of 48, -50 46 of 48, +40 40 of 44, +50 44 of 44). OFFSETWARN built: a note beside every offset field (zones page, wizard steps 3 and 7, safety setup) and a warning in the web and LCD start check; accepted range and guards unchanged. Left: the cause (the safety processor's rule of 75 C over the setpoint at -50, lifting the 30 C cap does not cure it), only if the owner wants large offsets to work. | the cooling fix review 2 |
| M | **G1-HOTSTART-1Z (hold-duty seed built; three things left, host-simulated):** a fresh start on a hot kiln without a stored model now begins with the hold duty in the PID integral (48 hot rows: 20 faults to 14). Left: (1) a relay that welds in the first 2 minutes after a hot start is an accepted limit (HOTWELD: two cures failed the gate, `HOTSTART_STUDY.md` section 9, KNOWN_ISSUES HOTSTART); (2) a start at 1000 C with power 0.85 and at 1100 C is a kiln at its power limit that cannot follow the first ramp of 150 C/h, judged by guard 1 before the 45 minute shape history is full (KNOWN_ISSUES M7); (3) guard 3 with a structure 50 C or more hotter than the chamber still trips falsely (5 of 24 rows at +50 C, 16 of 24 at +100 C, 0 at +20 C): zones with a current sensor could skip the first off window of a run (the start check proves no weld), without a sensor there is no safe rule. Accepted limits: KNOWN_ISSUES HOTSTART. | `docs/sim/HOTSTART_STUDY.md` |
| M | **STEPCLOCK (owner 2026-12-31, built, host tests only, not on the kiln):** a vent or fan step skipped by a hot start continues where the profile would be, and a cold kiln now runs the relay steps in front of its first ramp; goes to the kiln with the next update. Dashboard line built (WARMNOTE: `warm` object in `/api/profile_exec`, "The kiln was already at 640 F, so the firing joined the program at step 3 of 6. Vent stays on for 12 min more."); the LCD has no free line without scrolling, so it says nothing there. Left (decided 2026-12-31): a ramp with rate 0 counts 0 s, so a step before it ends too late after a hot start; the plan itself has no time for such a ramp (`profile_plan_remaining.h` reports it unknown), so there is no estimate to borrow and it stays. | `PROFILES.md` warm start, hazard 1 |
| L | **WAITSTEP-EDGE (known limit; found in the G4WORN-STEEP review):** a one-zone kiln barely strong enough for the program (it ends 8 cones short without a step too), about 25 C behind at the end of a fast ramp stands still during a waiting vent or fan step there, and guard 1 stops the firing. | `docs/KNOWN_ISSUES.md`; attempt 1 failed the gate, `docs/sim/WAITSTEP_STUDY.md` (a cure must teach the hold power at the band edge) |
| M | **WELD-1Z-NOMODEL (found by INTBAND 2026-12-28):** a welded relay at 600 C on `ok3_1z` with default gains and no model is not found: the kiln needs full power to the end, so the weld changes nothing until it finishes at +0.44 cone (dev: guard 3 at 19530 s; INTBAND round 1: guard 3 at 20310 s; also at 900 C on `ok3_1z`, +0.46 and +0.29). Decide whether a weld must be found without a model. | `docs/sim/INTBAND_STUDY.md` section 6 |
| M | **TCDROP-ALL (2026-12-30, host simulation, `docs/sim/TCDROP_STUDY.md`):** all zones of a 2- or 3-zone kiln lost together fault at 60 s already (guard 7; the middle zone reads the safety board's thermocouple: host limit 30 s, its Pico trips S5 after 60 s blind). One-zone kilns with an independent thermocouple now ride 360 s (TCDROP-LATE, built, not kiln-verified); a gap of 10 minutes or more still faults there. TCGAP-OPEN (middle zone gap long after the lead back-off deferral) is cured at 300 to 900 s since LOSTTC-HOLD. The pause package's guard 4 fields `g4r_*` still have to be kept by `thermal_guard_reset_keep_drift` (see the comment block there). | `docs/sim/TCDROP_STUDY.md` |
| L | **TCDROP-REP (2026-12-30, host simulation, `docs/sim/TCDROP_STUDY.md`, review):** the thermocouple of a one-zone kiln that drops out for 3 to 5 minutes again and again (every 15 to 60 minutes): four of five simulated kilns finish, up to +0.65 cone (`ok3_1z_sep`, 300 s every 25 minutes); the 90 minute kiln ends in guard 4 after 40 minutes or more. One step back per 50 C of progress is the bound that keeps a loose contact from holding a firing near its peak; 20 C was no better. A 3-zone `ok3` with a thermocouple per zone, all lost together for 200 s every 25 minutes or 300 s every 30 minutes, also ends in guard 4 (second review). Before TCDROP-LATE the first such gap ended the firing. Also open: one gap of 5 minutes that starts exactly 8 C under a cone 10 peak ends `nom1k` at +0.54 (it climbs the last degrees twice; 0.00 without a gap). | `docs/sim/TCDROP_STUDY.md` |
| M | **WELD-REPORT (built 2026-12-29, host-tested, not kiln-verified; open points only):** a heater relay stuck on is now looked for at every start and autotune start (K4 closed, every zone relay held off, each zone's own current sensor read against the 1.5 A floor for 10 s; the start is refused as a fault with the zone named) and at the DONE end of a checked firing (K4 is kept up to 12 s; a notice stays until the next start check that looks and finds none). Open: (1) a kiln flash and a kiln check of the real K4 pull-in time, the watchdog's 2 s K4 timer and the current sensor's fall time (the constants are host-derived); (2) a Stop button and a fault end open K4 at once and do not look, so the next start check finds the relay; (3) a kiln without a usable own current sensor on a zone is not checked at all (a weld there is found only by guard 3's rate path, G3WELD-NOCT) and a weld on a zone whose thermocouple is lost on such a kiln is still found late (large plant, no model: true 1412 C, +15.75 cones, same on dev); (4) the status struct grew by one aligned word (1792 B). | `docs/sim/WELD_REPORT_STUDY.md`, `docs/sim/TCGAP_STUDY.md` |
| M | **TCGAP-TWO (round 2 built 2026-12-28, host-simulated, not kiln-verified; `docs/sim/TCGAP_STUDY.md` section 9):** two or more lost thermocouples no longer fault a slow working zone (alone rule: stand-in for the missing peer in guard 1, 1 h memory, end FINISHED SHORT `tclost_end` naming the lost thermocouples). Open: (1) a real fault of that zone is found later than on dev in 11 of 132 rows (dead +774 s at most, ok2 cone 04 peak - 30 C; frozen +600 s) and 12 of 90 rows without a current sensor; (2) a welded relay with the others lost ends short instead of a guard 1 fault in 10 of 17 rows (guards 4, 8 and the Pico overtemperature were not exercised there); (3) kilns without a current sensor: the review found 14 of 54 healthy rows ending in a fault; round 3 adds the no-sensor sag end (`alone_sag_ok`), see `docs/sim/TCGAP_STUDY.md` 9.10; (4) faults that start 15 min to 2 h after the loss and two-zone kilns were not re-run or simulated; (5) not tried on a kiln. | `docs/sim/TCGAP_STUDY.md` 9 |
| M | **LOSTTC-REST (2026-12-30, host simulation; what LOSTTC-HOLD leaves open, docs/sim/LOSTTC_HOLD_STUDY.md "Open"):** (1) LOW: the other two finished-short ends (a worn kiln whose zones all turn over, `finish_short_glaze_end`, and the drift end `finish_short_drift_end`) still refuse to act while another zone rides through; no row of the study needs them. (2) LOW: a reading that freezes or slides for 10 to 15 minutes before it is lost teaches the ratio up to 1.4 cones more (weakly coupled plant); stop learning when a reading becomes suspect. (3) Two of three lost, only the top zone left on ok3: +1.3 (cone 6) and +1.7 cone (cone 10) in the middle zone. | docs/sim/LOSTTC_HOLD_STUDY.md |
| M | **COUPLING-G4 (measured 2026-12-27, rerun on a good binary, not built; `docs/sim/COUPLING_G4_STUDY.md`):** an all-zones autotune stores no coupling (Accept clears it), so the guard 4 fault reported after an autotune has no production path; a hand-set or imported matrix beside an all-zones K counts the coupling twice. Sim: ownerkiln3 with the log gains, cone 10, 100 % power, column ratio 0.115 and above faults in guard 4 on the top zone at 17.8 to 18.0 h (duty rail, gap 32 C against the 30 C line, finished short or -1.3 cone without coupling); no other plant or gains fault. Open: whether a duty-rail zone with a gap under the weak-zone line should finish short (needs real-fault rows first); why ratio 0.10 passes with the same gap; ownerkiln3 own-autotune result, cone 6, no current sensor: guard 3 false 'welded relay' at 23 min (package G3OWNRES). Harness: `sim_realexec` now refuses a binary with the ramp assist off unless `RX_NORAMP` (CONE04-UNDER, `docs/sim/CONE04_UNDER_STUDY.md`); other earlier studies run on a binary built from a tree with an unclosed comment should be re-checked by their self-check line. | `docs/sim/COUPLING_G4_STUDY.md` |
| M | **ATRELAY-L (done 2026-12-24, atrelayl2: host-simulated, not kiln-verified; ATLOW_STUDY sections 13 and 13.9):** a dwell-only result now stores 0.25 x the cold tangent plus the heater window as the model dead time (200 to 216 s, was 620 to 684 s), the ATTIME rule, one argument in `az_res_simc`; the layout fingerprint and relay-checked results are unchanged. Pooled e3q dwell-only hold overshoot excess +1.40 C to -0.03 C; 37 ruled e3q bounds removed. Older saved results keep the old value. Caveats: without a per-zone current sensor one new guard 1 trip appears in the tube sim (x2 plant, cone 10; the owner's kiln has the sensors); on the tube plants the change is better at cone 04 and neutral to slightly worse (over-fire up to +0.23 cone) at cone 6 and 10; at 10 seeds 9 of the removed e3q entries would come back (the pass depends on the 5 gate seeds). Original finding: a dwell-only (relay skipped) result stores the cold tangent dead time plus one heater window as the model dead time, 629 to 676 s in the four reviewed runs against 68 to 85 s for a relay-checked result on the same plant. Decide whether to scale it down, as package ATTIME does for relay results that fell back to the tangent. Measure the firing effect first; the firing sims of the saveable rows already match relay-checked results within 0.08 cone. | `docs/KNOWN_ISSUES.md` AUZ-04, `docs/AUTOTUNE_ALL_ZONES.md` "Saveable on request" |
| M | **G4WORN-STEEP (built 2026-12-31, host-simulated, not kiln-verified; `docs/sim/G4STEEP_STUDY.md`):** `plateau_steep_kiln` turns 7 of 10 guard 4 faults of a worn healthy kiln (zones falling together at their rail) into finished / finished short; 3 stay faults (a holding peer, noise 2 C, weak zone at full power cone 10: guard 2 63 s later). Known cost: a healthy kiln with a -15 C slipped thermocouple finishes (bottom zone -0.94 cone) instead of faulting. Remaining: the three rows, kiln verification. |
| S | **CLEAN1-OPEN (cleanup review 2026-12-28, remainder):** (a) C4: `thermo_reading_ok` repeats the bits of `max31856_fault_invalidates_tc`; no wrong result, but calling it needs `max31856_codec.c` linked into about ten host executables. (b) Package 4 (dead code) is done except: `zones_config_set_kiln_volume_dl` (CFGOWN setter), the test-only witness commit functions (`profile_executor_witness_commit`, `_tc_commit`, `_take_learned_start`, tests exercise them), C17 `sim_autotune_ab.c` comment (C7), U20 `pico_auto_update_boot.c` comments (SHAREDCONST). (c) Not done here because other packages hold the files: C1/C2/N4/C6 (autotune_engine_allzones_relay.c, profile_executor_run.c), C7. Packages 2, 5, 6 are open as in `clean_judge.md`. | `docs/KNOWN_ISSUES.md` |
| S | **CFGOWN-OPEN (owner_judge package 2, built 2026-12-28, host-tested, not kiln-verified):** one batch owner for the zones config (restore, swap, reset, all-zones accept), update start refused during those, zone normals after the restore commit; see `docs/HTTP_POST_OWNER_MIGRATION.md` last section. Review 1 fixes done (refusal text and JSON name `settings_change_in_progress`, relay count during a failed restore write, writer test repeated after the claim, continuous tuning OFF refused during a batch, stale install request retried, kiln change clears the old kiln's currents and cone offsets). Open, accepted: (L5) the ceiling RECONCILE claim also refuses an update for microseconds; (L6) a setter that passed its test just before `batch_begin` can have its value stored by the batch's own save; (L7) a failed heater-current save after the zones commit stops the later restore stages (reported as partial); `kiln_cfg_store_apply()` (no production caller) still ignores the result of `zone_normals_invalidate_mask()`, which on the flash worker would be refused inside a batch; the Pico's own normal-current record is not cleared by a kiln change (KNOWN_ISSUES BACKUP-GAPS item 1). | `C:/wt/coord_tools/owner_judge.md` |
| M | **KILNMODEL (2026-12-24, host-simulated, round 6a):** `ownerkiln` plant (8 fitted values; replay gate within 0.14 C; hold-energy total 0.57 and the heat-only hold-out FAIL their targets, reported; zone coupling not determined; **extended 17 h 54 min cool-down test 2026-12-25: the plant misses the cool-down limits after 6 h 07 min (mid and top 7.9 / 7.6 C RMS at 8.5 C ambient, 4.9 / 4.7 at 12 C, plant too cold), a 8-value refit also misses its gates (candidate `fit/final_params_cool18_candidate.json`, not adopted); a structure change would be needed; ruling 2026-12-25: not now, the error builds up at 140 to 55 C, far below firing temperatures**). The log reaches 598 C, so four brackets (low, nom, high, asrun; full-power reach 1480 / 1367 / 1267 / 1038 C bottom; picked, not fitted). Rows (3 zones, kiln maximum 1355 C, sensor on with the guard 1 relief and off): no bracket gives a saveable cone 6 level result and nom at the default level saves nothing (all or nothing); high and asrun default-level sets are saveable on request only; ATBOUND reproduced on nom; without sensors guard 1 trips the cone 6 autotune of nom and asrun (not high or low); the old one-zone rows and ONEZ-G3 stay withdrawn (harness artefact). **ONEZ-PLANT built (host simulation, everything above 600 C extrapolated):** a true one-zone ownerkiln (one engine and executor zone, one relay on all three element groups, one mid thermocouple, three sections still simulated; replay under the logged whole-kiln mean duty within 0.0000 C of the three-zone replay; the wizard volume 197 L and power 10,800 W set for its rows, which changed only the engine's start estimate). Rows (`rows_onez/`, 4 brackets, sensor on and off, kiln maximum 1355 C): all 16 autotunes finish (10 h 53 min to 14 h 32 min, none trips; every result is a relay fall-back result, saveable on request only); low and nom fire cone 6 and cone 04 within 0.06 cone at the thermocouple but leave the top section 0.7 to 1.4 cones and the bottom 0.6 to 0.7 short; **high cone 6 over-fires +0.79 cone at the thermocouple (an instance of ONEZONE-2, not fixed)**; asrun stalls at 1029 C: with a safety thermocouple the firing finishes short (no fault) at the same second as the guard 1 fault of the same firing without one (10 h 54 min cone 6, 12 h 59 min cone 04), which is the open remainder of ONEZONE-1. Open: a cool-down above 600 C, the line voltage, a firing to cone 6 on the real kiln, a bottom or top thermocouple one-zone row set. | `docs/sim/OWNERKILN_MODEL.md` |
| M | **OKROWS-WIZ 3-zone ownerkiln rows run without the wizard volume and power values** - 3-zone ownerkiln rows run without the wizard volume and power values; re-run with them set (volume 197 L and the zone power, as `sim_autotune_e3q.c` sets them; the whole-kiln power 0x0319 is not read when the per-zone power is set) and compare. The one-zone rows already run with them; they feed only the start-time estimate (estimated first-heat rate about 6.6 C/min, under the 20 C/min gate). |
| H | **AT-HEADROOM (open, HIGH; host-simulated on `ownerkiln`, extrapolation above 600 C):** the all-zones autotune at the cone 6 level stores nothing in any loss bracket of the owner-kiln plant (no heater headroom at 1222 C; headroom level about 830 to 1010 C; the checkpoint judges headroom at 919 C only). Built: P1 relay fall-back (a relay result out of bounds gives all zones the hold-only gains, saveable on request); P2 per-zone acceptance (a stationary unconverged zone takes the midpoint of its window mean and fit when they agree within 3 percent, LOW_CONF on that zone only; a relay fit failure with such a zone stays refused; P2 alone makes no ownerkiln row saveable). Measured, not adopted: P3 wide settle (the hold starts in the transient, four saveable rows got worse; [ATHEADROOM_P3](docs/sim/ATHEADROOM_P3.md)); period trigger under 3 windows. Measured, open ([ATHEADROOM_P4PRE](docs/sim/ATHEADROOM_P4PRE.md)): P4 headroom found while climbing: at threshold 0.80 the nom bracket ends DONE in 14 h 31 min at 962 C, saveable on request, but 0.80 lowers healthy presets by about 20 C; at 0.85 nom runs into the 16 h cap; time-aware and budget-based thresholds also lower healthy presets ([ATHEADROOM_P3B_P4](docs/sim/ATHEADROOM_P3B_P4.md)). Built and rejected: P3b stationarity floor (the result it makes saveable faults a cone 04 firing without current sensors, and low test levels lose accuracy; section 4 of ATHEADROOM_P3B_P4). Built 2026-12-25: rule B6 (threshold 0.80 only when the hold power extrapolated to the stated level exceeds full power; two or more zones; off once the checkpoint has planned a lower level), the falling-element rule in SETTLE after a lowering from CLIMB, and a flagged test stop for a zone pinned in the DWELL after a lowering ([ATHEADROOM_DESIGN](docs/sim/ATHEADROOM_DESIGN.md) sections 8 and 9): nom cone 6 ends DONE at 13 h 38 min and 976 C, saveable on request; no result of origin/dev on the healthy probes is lost; three weak-element runs become saveable without a request (accepted, [KNOWN_ISSUES](docs/KNOWN_ISSUES.md)). Next: the low bracket still ends unsoaked at the 16 h cap at the cone 6 level and needs its own rule; P5 headroom on ramp 1 (the asrun bracket never reaches the checkpoint); re-fit the brackets above 600 C from the 2026-12-25 kiln run. Docs: [ATC6_STUDY](docs/sim/ATC6_STUDY.md), [ATHEADROOM_P4_REACH](docs/sim/ATHEADROOM_P4_REACH.md). **On ownerkiln3 and the dev tip (AT_OWNERKILN3, 2026-12-26, [study](docs/sim/AT_OWNERKILN3_STUDY.md)) the statement "stores nothing at the cone 6 level" no longer holds:** cone 6 level 3 of 9 rows saveable on request (6 refused at the 16 h limit, test taken at 938 to 987 C), default 6 of 9, cone 5 9 of 9 (13.6 to 15.2 h); no row trips. The all-zones result's middle zone has no loss curve, and cone 6 firings with it stop at 1092 C in 16 of 21 nominal rows (reach is a threshold, not one cause). |
| L | **G1NOCT (measured 2026-12-24, study only, nothing landed; `docs/sim/G1NOCT_STUDY.md`):** the one new no-CT guard 1 trip of atrelayl2 (x2 44000 stock 910, cone 10 hold 10, zone 2 at 16.87 h) is reproduced and explained (arrival-wait deferral 300 s spent, no finish-short latch, one zone over the 0.85 at-rail gate, rise 0.107 C/min); 1 in 182 no-CT rows, none on the main grid, none with current sensors. Measured fixes on scratch builds: guard 1 deferral for the whole arrival wait capped at 900 s (0 cone change, fault part unchanged) or a no-CT relief within 8 C of the setpoint; not landed, no unit test or negtest yet, arrival-wait dead-element row not run. Coordinator ruling 2026-12-24: documented only, no firmware change now; the capped whole-wait deferral is the candidate if a kiln without current sensors shows the trip. | `docs/sim/G1NOCT_STUDY.md`, `docs/sim/data/g1noct/` |
| M | **NOCTHOT (built 2026-12-26, second review 2026-12-27; host-simulated, not kiln-verified; `docs/sim/NOCTHOT_STUDY.md` sections 8 to 10):** guard 1's current relief skips its current clause, and the plateau end accepts the guard 1 trip, for a zone that never delivered a usable current sample this run (reading 600 C or more, window not falling, peers as before). Hold-off limit 30 h at the rail (`EXEC_NOCTHOT_LIMIT_H`, pinned by a unit test; 20 h ended the as-run and nominal cone 10 firings of a kiln at its ceiling 0.8 cone short). The relief holds only while the HIGHEST peer's 900 s running mean commanded duty is at least 0.90 (`EXEC_NOCTHOT_PEER_DUTY`, per-zone mean in `.bss`; the first form, the mean of the peers at 0.85, faulted a healthy kiln restarted near the top, so 0 of 17 restart rows were repaired; now 15 of 17, none lost). The finished-short notice names the zone that really tripped with its own reading (web, LCD, event log); with no current sample on a multi-zone kiln the LCD line is "Check all elements+thermocouples" and the web text says to check every zone, for the plateau end and the stall end alike. Measured (second review, `docs/sim/data/nocthot/m4/`): 162 rows with current sensors identical to the code before the package; healthy sensor-less whole kilns ending as the sensor kiln 34 of 45 (base 11), one weak zone at 85 / 70 / 50 % 35 of 54 (base 20), no healthy row worse than before the rule change; pause rows after PAUSEFIX unchanged with sensors, sensor-less ceiling rows finish instead of faulting. **Open:** (0) over-fire is a small class, not one row: 11 of 453 sensor-less slide and stuck rows (size_6h, slides 0.05 to 0.3 C/min and stuck readings from 600 to 1000 C, cone 04, 6, 10) end more than 0.35 cone over target and hotter than the code before the package, worst +5.18 cone (cone 6, slide 0.3 from 850 C, zone 2, seed 33, FAULT at 13.7 h), next +3.51 (two rows), the rest +1.06 to +2.23; cause: a reading sliding low while the peers are at the rail, so the gate is open; the code before the package has the same hole and larger (rows above +0.35 cone on it: 70 of 120, 51 of 144), and kilns WITH a current sensor have it too (12 of 48 rows, identical on all code states; gating it there changes 15 of 54 one-weak-zone rows and pinned rows: needs its own design); (1) a dead zone without a sensor at 600 C now finishes short at 34 h instead of a guard 1 fault at 16 h (a smaller limit ends it sooner but turns cone 10 firings of a kiln at its ceiling into a finish-short about 14 h early: owner choice, one constant); a restart near the top of a cone 10 firing on ownerkiln2 (2 of 17 restart rows) uses the 30 h again and still ends by guard 1 at 30 h; (2) one-zone kilns with no sensor: dead elements still fault (guard 4), a welded relay or a slipped thermocouple at the plateau now ends finished short at the old second; (3) the as-run cone 04 guard 3 false trip without sensors (0.3 to 0.9 h, model present, current veto missing; it also stops every ownerkiln3 row at full power, so over-fire on that plant was measured at 90 % power only, 30 rows, none over); (4) 25 % power kilns (ceiling under 600 C) still fault; (5) real-kiln check of the near-ceiling climb rates; (6) mixed kilns (one zone with a sensor, others without) and sensors that appear or die during the firing were not rerun with the highest-peer rule. | `docs/sim/NOCTHOT_STUDY.md` |
| M | **NOCTHOT-ONEWEAK (open, 2026-12-27; host-simulated):** a kiln without sensors with one 10 to 20 percent weaker zone still faults on guard 1 instead of finishing short. size_6h, cone 04 and 6, each zone 90 or 80 % element power (`docs/sim/data/nocthot/m4/*_weak2.csv`, 12 rows): the kiln with sensors completes all 12; without sensors the rule ends 10 early, 6 as a guard 1 FAULT (10.1 to 11.5 h) and 4 finished short at the second the code before the package faulted, 2 to 45 cones under. The healthy peers hold their setpoint and throttle, so the peer gate is shut; without a current sensor this cannot be told from a low-reading thermocouple, so no relief was found. Owner rule "a weak kiln finishes short and is not faulted" is not met for it. Wanted: end as finished short (heat is off either way) instead of a FAULT. Not built. The earlier wording that such kilns "now end finished short" was wrong for these. | `docs/sim/NOCTHOT_STUDY.md` section 10 |
| M | **ATBUDGET (measured 2026-12-24, host-simulated, not kiln-verified; `docs/sim/ATBUDGET_STUDY.md`):** question: may a result whose test was lowered by the 16 h budget (`T_TEST_BUDGET`) be saveable on request? Measured: 16 rows carry the flag (main grid 11 of 126, x2 and x3 grid 5 of 56); 13 end in a reach stop with no dwell and no gains and stay blocked by `REACH_STOP`; 3 (all main grid, 33000 mass: slow Top stock 1200 to 1164 C, slow Top 1.0 1200 to 1195, fast stock 1220 to 1218) finish with a dwell and `RELAY_SKIPPED|RELAY_TIME` and would be saveable if only this flag stopped blocking. Their gains equal those of a run stated directly at that level (Kp within 2 percent, Ti within 6 percent, cones within 0.04) and fire within 0.2 cone of the relay-checked run on the same plant, no guard trip with or without current sensors; the fast plant is inside 0.35 cone, the slow plants are outside it exactly as their relay-checked results are. One-zone kiln (scratch switch, 10.5 kW class, averaged owner preset, `data/atbudget/atbudget_onezone.patch.txt`): 5 of 168 rows, same picture (two nominal inside 0.35, three slow outside as relay-checked). The stated reason for blocking (E3v: e3q abstract presets fire worse than the oracle, 2.7 to 7.5 C over, guard trips) no longer holds on dev tip: re-run at 10 seeds the budget runs are 0.5 C or less over the oracle with no trip (since atrelayl2). Recommendation: saveable on request with a note, the atrelay rule (dwell done and soaked, no other blocking flag, never automatic, note names stated and taken level); **Built as atbudget2 (2026-12-24, owner decision "measure first, then show + I save"; host-simulated, not kiln-verified):** `T_TEST_BUDGET` is in the save-on-request set; a budget result with a soaked dwell and no other blocking flag is saveable on request, never automatic; one note on the zones page and the dashboard names the stated and the used level and says the relay step did not run; main grid blocked 19 -> 16, saveable 7 -> 10, nothing else moves. | `docs/sim/ATBUDGET_STUDY.md`, `docs/KNOWN_ISSUES.md` AUZ-04 |
| M | DONE (frozentc, on the frozentc branch): guard 1 false trips on a tubed kiln fired with the placeholder PID before the first autotune (real rate, plain 1200 C hold: 7 trips in 1 h, window-average duty 0.865 over 300 s, 0.722 over 900 s; the 300 s window is shorter than the cold tube lag of about 437 s). Built: a 600 s guard 1/2 climbing-window floor for a declared tube with no stored model (`CLIMB_WINDOW_FLOOR_TUBE_S`, `thermal_guard_climb_window_floor_s`; a tubed zone with a model keeps at least 600 s too) removes the false trips (7 -> 0); it delays dead-element, K4-open and half-power catches by about 300 / 600 s; bare unchanged. Pinned in `test_thermal_guard.c` and `sim_tube_study` part `tubefloor`; `SAFETY_CASE.md` records the added 300 s. | `docs/sim/FROZENTC_STUDY.md` |
| M | Fit-fail overshoot on 0.7-power small kilns: with guards 1 and 2 no longer aborting the run, `small_tau30_pwr0p7@fitfail` M1 overshoot excess is 4.25 C and `small_tau60_pwr0p7@fitfail` 2.58 C against about 1.2 C at the bootstrap (the bootstrap measured them before the bring-up abort hid them); K_i 0.053 against the 0.050 gate. Engine tuning, no fix in G12 | `docs/sim/GUARD12_STUDY.md` |
| M | At real rate with the bring-up gains a healthy zone sat about 19 C under its setpoint for 30 minutes with a flat reading while its duty rose from 0.3 to 0.81 (tube real-rate plant, ramp lock held for a lagging zone 2, 14100 to 16200 s); control quality during that plateau is to be looked at with the autotune work | `docs/sim/GUARD12_STUDY.md` |
| M | Real-executor harness (`sim_realexec`, `docs/sim/REALEXEC_HARNESS.md`): runs the production executor, CT feed and Pico guards on the sim plant; self-check pinned in the host-test tier. Open: (1) on a kiln whose wizard max ramp is 300 the start gate refuses 19 of the 28 built-in profiles (profile_executor_run.c:715, direction ignored): 13 by a heating segment (03DSFF, BRTF05, BRTF6 316, PLC6CR, MDDCL, and the eight crystal profiles FSCG1, FSCGB1, FSCGCL, FSCGWM, FSCRGL, FSHP1, FSHP3, FSNM5 with a 500 C/h heating ramp) and 6 only by a cool (04DSDH, C04PLTP, C5DHSC, C6DHSC, C6IRED, PLC6DS); (2) a permanent -200 C step on one zone (no stored model) lets the firing finish DONE at 17.1 h with that zone 9 cones short and no fault (fixed gains) or +4.9 cone over on the neighbours' duty (autotune gains); a persisting reading step of 25 C or more now raises a web notice (tcstep, never a fault; STEPFAULT_STUDY result section) but ride-through's ware result is unchanged (RTCLOSED_STUDY), and a PID zone with no stored heating model gets a start warning; (3) hand mirror vs real executor on hold-0 rows: DONE 2026-12-22, the mirror now runs the dwell at every hold-0 segment end, keeps the dwell tick and staggers the zone windows (`docs/sim/C6SLOW_STUDY.md` sections 1 and 5; all slow cone 6 rows within 0.03 cone / 0.05 h of the real executor; the old behaviour is KILN_SFE_OLDMIRROR=1; the tube-study firing pins moved with the staggered windows). Rerun table B (`KILN_TUBE_PART=rehearse` + `RX_FILE`) after any fix. |
| M | ATHIGH follow-ups (all-zones autotune at a stated level up to normal firing temperatures, `docs/sim/ATHIGH_STUDY.md` section 7; host sim only): atpage landed defects 2, 6, 8 and the announcement of 3. Open, other packages: defect 1 (relay swing bar trips a healthy zone from 1100 C), 3 (quality of the lowered result, blocking decision is the owner's), 4 (start estimate blind to the plant), 5 (kilns 2 to 3 times slower), 7 (guard 4 in the settle, open pending a real-executor run) |
| M | **ATSETTLE (study 2026-12-26, prototype only, host-simulated; `docs/sim/ATSETTLE_STUDY.md`, data `docs/sim/data/atsettle/`):** owner request to let the kiln's behaviour end the autotune settle at T_test (today every zone within 1.5 C for 5 min, 4 h limit; 2.9 to 3.8 h on the ownerkiln plant, always the middle zone coming down from +5 to +9 C at 1 to 3 C/h; the real hold of 2026-12-25 shows the same tail, the real settle at 948.5 C was still running when the study ended). Integral correction at arrival changes the duty by only 0.003 to 0.008 (the tail is stored heat, not integral) and moving the shared level cannot work (zones 3 to 6 C apart): neither recommended. Recommended (optional, size M, patch text `recommended_change.patch.txt`, not shipped): end the settle when every zone is within 10 C of T_test and under 3 C/h for 10 min after at least 20 min, store the measured mean level as T_test (offset reported, up to +-6 C seen), and run the dwell stop rule on a rolling 90 min window with an 8 h elapsed limit. Minutes saved (simulated): ownerkiln nominal default level 112, low 227 (refused becomes storable), high 19, as-run 0 (can become refused), nominal cone 6 0; one-zone default 99, cone 6 0; e3q presets mean 19 min per run, up to 2.6 h; no trips, no state changes, cone excess unchanged, but sim_at_e3q pins (aux-on run length in 14 presets, known-shift bounds) must be re-ruled. The earlier parked study (2026-12-21, short integral time breaks bring-up guard 1) stays valid. **Ruling 2026-12-25:** not built yet; first replay the whole real settle of 2026-12-25 through the rule (the top zone's reading there jumps with its own heater, so filter it or judge the middle and bottom zones) and refit the ownerkiln plant above 600 C, then decide on those rows. **Replay done 2026-12-26 (`docs/sim/ATSETTLE_REPLAY.md`, data `docs/sim/data/atsettle_replay/`, measured on one real run):** the rule would have ended the 119 min settle after 43 to 69 min (middle and bottom only 43 min; the top's 10 min slope is unusable, 10th to 90th percentile -46 to +32 C/h), but the dwell then accepts at 10:28 to 10:52Z whatever the start (the middle zone is flat only about 4.1 h after arrival): 0 min saved on the whole run. **Ruling 2026-12-26: not built;** it saves nothing on top of ATDWELL-A on the real run and adds a plateau hazard (the middle zone sat 9 % above its later duty for 2 h). Look again only after ATDWELL-A has run on a real kiln | `docs/sim/ATSETTLE_STUDY.md` |
| M | **TCNOISE built (advisory detector, run card, LCD line, autotune result flag); pending only:** (1) the LCD line looked at on the device (steady while idle, in turns with the progress block while running); (2) an autotune with the detector on the real kiln's thermocouple noise (the relay phase has never run on the real log). | `docs/sim/TCNOISE_STUDY.md` (built note at top; patch text `docs/sim/data/tcnoise/recommended/`) |
| M | **TCFILT-BUILD: low-pass on the control reading of a disturbed zone; tried 2026-12-26, NOT shipped (`docs/sim/TCFILT_STUDY.md` sections 5 and 6; patch text `docs/sim/data/tcfilt/`).** Ruling 2026-12-26 (the older entry): build a first-order low-pass in front of the tube lag correction, time 0.1 x the measured dead time, at most 1/3 of the heater window and 30 s, off below 5 s, on only while the TCNOISE detector has latched the zone, guards and the Pico on the raw reading. Tried since, as that ruling asked (raw guards plus a filtered PID input only): on the disturbed rows the cone error does not change (0.00 to 0.05 cone, seed noise), the heater's 60 s window duty has the same spread (the window latch removes what the filter smooths; only the PID's tick-to-tick jitter drops 25 to 45 percent), one-zone cone 6 gets 3 filtered trips against 2, dead element / frozen / slide are found 40 s to 2 min later; healthy rows and the present settings (no stored dead time: filter off) are unchanged. So it is not built. Pending only if wanted: a window-start sample / window-mean duty instead of a low-pass. Separate small item, still open: guard 1 inside the autotune trips falsely at constant 8 C steps (simulated, 4 of 5 one-zone runs); 60 s means at both ends of its window do not remove it (4 of 5 become 5 of 5); try persistence instead of averaging, with dead-element detection no later than today. |
| M | **HOTSAVE: settings are never locked by temperature (owner 2026-12-26 "dont lock any settings while idle"); built, pending:** (1) on the real kiln, the first save at a hot idle kiln (zones page, backup restore, kiln config apply) and the refusal sentence "The kiln is at N F now. Set the maximum temperature above that, or save it after the kiln cools." on a deliberately lowered maximum, read on the page; (2) decide whether a manual gain or model edit on the zones page should clear the adaptive tuner's kept Ki baseline and the model fit context (today only an autotune Accept clears the baseline; the clear dispatches to the flash worker, so it cannot run under the zones lock; see `docs/SYSTEM_MODE_GATE.md` section "Settings are never locked by temperature"); (3) a factory reset or config apply that must lower the ceiling under a hot kiln is refused for that one value, no override exists (owner call whether one is wanted). |
| M | **LOGTUNE: heating settings taken from the 2026-12-25/26 autotune log of the real kiln.** Waiting on the owner: the top thermocouple checked first, then the settings entered (gains together with K, tau and dead time, never the gains alone: without a stored model guard 3 trips falsely within 17 to 28 min of a cold start in every simulated cone 04 and cone 10 firing), then a watched cone 04 firing with witness cones. | `docs/sim/LOGTUNE2_STUDY.md` |
| M | **Repeat the older studies on `ownerkiln3`** (variant 5, refitted 2026-12-26 on climb, hold and the whole cooldown to 291 C; `ownerkiln2` was up to 111 C too hot in the cooldown). Known misfits: middle hold duty 0.25 against the log's 0.33 to 0.36, middle creep still falling at 3 h where the log settles after 2 h, everything above 951 C extrapolated. **Done 2026-12-26 (AT_OWNERKILN3, `docs/sim/AT_OWNERKILN3_STUDY.md`, dev tip b043a7a03):** the all-zones autotune at 11 levels, ATPLAN-SOAK, ATHEADROOM's cone 6 claim and the LOGTUNE2 gains against the autotune's own (cone 04 equal, cone 6 reaches 1183 C only with set L). On the dev tip and the stock harness (guard 8 off) cone 10 with set L finishes short at 17.5 h (-7.9 cones, no fault) while the bench gains still fault guard 4 at 14.7 h, so C10G4 is no longer "cone 10 faults with L". Still to repeat, in this order: ATSETTLE (settle 2.5 to 3.8 h here), ATC6, C6SLOW, then ATHIGH, C10WEAK, G4FOLLOW, LOWHOLD, LOWTEMP_FF, G1QUICK, G3NOISE, CPHOLD. | `docs/sim/OWNERKILN3_MODEL.md` |
| H | **G3EARLY (guard 3 faulted a healthy ownerkiln3 cone 04 firing 1.2 h after an 18 C start; BUILT 2026-12-27 with two review rounds, host-simulated, not kiln-verified; `docs/sim/G3EARLY_STUDY.md` sections 4, 9 and 10):** the middle zone warmed by the driven end zones was heat-off for 56 min; rise 60 C reached the margin (20 C + 40 C sensor proof). Built: the plan's rise as an allowance on the margin for a model zone while its current sensor proves the relay open or the driven neighbours explain the rise (mean duty 0.1, rise under half the full-power rate), counted only above the zone's reading at the window start and at most 15 C above the plan without the sensor's proof; element current over 1.5 A for 60 s removes it; rate-path coupling from 0.1 for a model zone. Healthy: 432-row grid guard 3 before 3 h 92 to 56 (with a sensor 8 to 0), 40 C/h plan 38 to 6 of 72. Trade on 684 weld rows per plan (not just the 150 C/h plan): found later than before 73 of 591 on the 60 C/h plan, 24 of 580 on the 150 C/h plan; weld rows with a sensor stuck at zero and weak or aged elements are in it; a rate-4x weld that no guard finds under-fires the other zones by up to 0.94 cone. Pending: kiln check on the next real firing. |
| S | **G3OWNRES built (round 2): cold-zone neighbour-heat allowance, one-zone catch-up rule, 180 s slope in the rate path's neighbour test** (`docs/sim/G3OWNRES_STUDY.md`); host-simulated, not kiln-verified. Open limits: ownerkiln3 cone 6 without current sensors still false-trips at a 5 C start, with a 30 s window or a 20 s minimum on-time (larger constants lose welds); one weld row found by dev only. |
| S | **FFBOUND** the cold start of a firing over-drives every zone that has a stored model (host sim, `docs/sim/COLDDRIVE_STUDY.md`, not kiln-verified): the climb feedforward is fitted hot (K/tau 0.088 C/s per duty against about 0.17 cold), so the node runs 43 C over the plan at 15 min while the reading (tube lag) sits on it, then the reading is 10 to 37 C over the plan under 200 C. Not a peer problem: the ownerkiln3 middle zone's feedforward is only 1.05 to 1.11 x its peers' (all three zones over-drive), so a peer bound binds nothing. Remaining G3OWNRES false trips (cone 6, 5 C start, 30 s window, 20 s minimum on-time) come from this. Prototype: climb x s(T), s 0.4 at 20 C to 1 at 200 C of the zone's own reading: model rows 10 .. 37 C -> -2 .. 23 C, guard faults 15 -> 11, but 11 of 187 healthy rows finish 5 to 62 min later, one row 3 cones short (ok3_3z L 250 C/h with sensors), 23 of 195 weld / dead / weak rows found 1 to 31 min later: gate failed, not built. Open: a rule that leaves the finish time of power-limited ramps alone (ramp assist stretch and arrival wait react to the slower start), milder s_min 0.7 and noise / power 0.8 grid not run. |
| S | **CANDLE-OVER** a candling hold (82 to 105 C) is overshot when the first ramp is 100 C/h or more and the kiln has a stored model fitted hot (host sim, `docs/sim/CANDLE_STUDY.md`, not kiln-verified): ok3_3z autotune result reads +16 C and its node +25 C over a 93 C hold at 150 C/h, nom_3z +27 C; 30 to 60 C/h is within +9 C. Taper-window x3 (and x3 with a feedforward floor) on holds under 150 C: no variant passes overshoot and arrival (<= 20 min) together, section 6; advice: first ramp 60 C/h or less. A slower last D C of the setpoint (D 35 / 45) also fails (section 8). The small kiln's +8 C is minimum on-time. Open: a rule that knows the cold response (first-heat rise per duty) **Ruling 2026-12-30: no control change** (same answer as LOWHOLD-ENTRY and LOWTEMP-FF); the program editor already warns above 60 C/h into a low hold (`lowHoldHint`). Do not study it again without a real recorded candling hold. |
| S | **G3SLOWRISE:** apply the slowing-rise rule (20 C, as the one-zone rule) also to coupled zones with a model and driven neighbours. Measured on the final G3OWNRES package (`docs/sim/G3OWNRES_STUDY.md` section 10): the 46 false trips go to 28, none left at the default timing, no weld lost of 380, 59 found up to 384 s later. Not built; double welds, pause and dropout rows and longer firings not run. |
| M | **G3EARLY2 guard 3 stops a healthy three-zone kiln without current sensors and without a model, 16 to 60 min after the start** (host sim, `docs/sim/G3EARLY2_STUDY.md`, cold-start trace in `docs/sim/COLDDRIVE_STUDY.md`, not kiln-verified; 24 to 32 of 540 swept rows). Two excuses tried, neither ships: any cold start loses 6 of 105 weld rows, only an ambient start (under 60 C) just moves the fault to the next heat-off. Ruling 2026-12-30: guard 3 stays as it is (autotune or current sensors remove the case). Cold-start rule studied (COLDDRIVE): bench gains with no model wind the integral while the reading lags (first 15 min: I 150 duty-s, P 120, of 255), so the node is 41 C over the plan at heat-off; holding the integral while the reading is under 200 C and below the plan takes bench-gain rows from 0 .. 34 C over the plan to -3 .. 10 C and fixes 9 of 15 healthy faults, but cold starts lag the plan by 10 to 19 C at 250 C/h, 62 of 187 rows finish later (up to 171 min), 46 of 195 weld rows are found later (median 739 s, up to 7724 s) and one new false fault appears: gate failed, not built. The noise, thermocouple lag, power 0.8 / 0.9, 60 C start and hot restart grid was not run. |
| S | **G3EARLY-FALSE healthy ownerkiln3 firings can false-trip guard 3 on a 40 C/h plan** (host sim, `docs/KNOWN_ISSUES.md`, `G3EARLY_STUDY.md` 10.4). Ruling 2026-12-27: guard 3 stays as it is. Three ways were measured and none passes the weld gate (`G3COAST_STUDY.md`, `G3PULSE_STUDY.md`), and the 78 of 120 trips need 3 C of reading noise, where the real kiln shows 0.05 to 0.10 C below 400 C (`G3PULSE_STUDY.md` section 10). Pending: only the two rows on bench gains without a stored model (5 C start, 661 and 1201 s); they go away when the zone has a model, so tell the user who fires a slow plan without one. |
| M | **ATDWELL-P2 (built 2026-12-27; host-simulated, not kiln-verified; `docs/sim/AT_OWNERKILN3_STUDY.md` "Built 2026-12-27", `docs/sim/ATDWELL2_STUDY.md` section 11, data `docs/sim/data/atdwellp2/`):** the second-chance floor of the autotune dwell rises from 3 percent at 120 min to 12 percent at 240 min: 61 of 81 ownerkiln3 rows saveable instead of 45, e3q 4443 of 4443 with 14 runs ending earlier and none later, the 16 newly accepted rows fire no worse (cone 04 -0.05 to +0.24 / -0.03 to +0.23 / -0.20 to +0.08, 0 trips), one-zone kilns unchanged. Open: a creeping zone accepted late stores a hold duty up to about 18 percent high (a low K) by design (floor x q / 2 h); not seen on a real kiln run yet. |
| M | **ATLOWLVL (built 2026-12-27; host-simulated, not kiln-verified; `docs/sim/ATLOW_STUDY.md` section 14, `docs/sim/MIDCURVE_STUDY.md` section 5):** an autotune result measured under 800 C is saveable on request with a note that a hotter firing needs an autotune at a higher cone, and the Start popup warns. A model outside the store bounds (K 5000, tau 86400 s; the middle zone of ownerkiln3 has K 8285 at 586 C) is stored scaled, K and tau by the same factor; only K over 20000 or tau over 172800 s is refused. Cone 04 finishes in 12 of 12 simulated firings with such results, cone 6 still fails with 586 C results. Tried and taken out: raised bounds with a second configuration version, and a radiative one-term curve (it hid a welded middle relay). Open: a middle relay that welds late in a cone 6 firing is mostly missed, with ordinary and with scaled results, and can over-fire that zone by about one cone (26 of 156 late welds with scaled results); guard 3 could add up the current seen in windows that are commanded off. A result persisted by an older build below 800 C is restored once without the `low_level` flag. |
| M | **HOLDCAP (built 2026-12-27, host-simulated, not kiln-verified; `docs/sim/HOLDCAP_STUDY.md`):** a healthy cone 6 firing with a 30 or 60 minute hold could over-fire after the hold-back cap (host simulation). Open: the kiln check of the lead-cap end; the LEADBACK thermocouple hint is missing where this end comes first (3 rows, study). The fix also cures the LOCKEDGE rows (cone 10 with 1800 s pause at 600 C +1.53 to +0.26, at 1000 C +1.92 to +0.26, cone 6 hold 30 with a 60 s pause at 1100 C +1.08 to +0.28). |
| M | **GLAZEHOLD-G1 (found 2026-12-27; the simple rule is built 2026-12-28, host-simulated, not kiln-verified; `docs/sim/GLAZEHOLD_STUDY.md` round 4):** after the peak a guard 1 or 2 trip of a zone with proven current ends the firing as finished short with the zone named. Pending: five welded-relay rows (undetected weld in the hold) also end finished short instead of fault (heat off at the same second); a kiln-side look at the text. |
| M | **HOLDBALANCE (built 2026-12-31, host sim, not kiln-verified, `docs/sim/HOLDBALANCE_STUDY.md`):** the peak hold ends where the hottest and coldest zone errors are equal (owner: under firing is as bad as over firing); 293 rows, 11 better, none worse, no new fault. Open: kiln check; best-end-time per row not computed; rows without a model and dead / weak 0.6 element rows keep their residue (ASSIST-RESIDUE). | `docs/sim/HOLDBALANCE_STUDY.md` |
| M | **ASSIST-RESIDUE: firings outside +/-0.35 cone with the ramp assist on (found 2026-12-27, host simulation, `docs/sim/CONE04_UNDER_STUDY.md` section 5, rows `docs/sim/data/cone04under/`, `docs/sim/data/couplingg4/q2.csv`):** `large` cone 6 +0.53 (100 % power), +0.51 (95 %) and cone 10 +0.44, +0.67 (90 %) over-fire with no weak-zone release (stretch 0 to 2.5 h); ownerkiln3 top zone cone 6 -0.81 and cone 10 -1.31 at 100 % power and every lower power row short (-2.8 to -8.0), ownerkiln2 cone 10 at 95 % unfinished at 60 h. The weak-top rows are the class of C10WEAK and the weak-top row (not new causes; this row only holds the current numbers on dev); ARRGATE (2026-12-28, `docs/sim/ARRGATE_STUDY.md`) ends the peak hold at the median zone's plan heat work while the arrival gate waits: nom with a model +1.0 to +1.6 cone -> +0.2, 4 rows now show the laggard at -0.4 to -0.6 instead; the other rows below are not re-run; the `large` numbers were measured before the HOLDCAP fix, which ends `size_6h_3z` firings with every zone a laggard at about +0.26: re-run them first, then find which end rule is left. | `docs/sim/CONE04_UNDER_STUDY.md` |
| M | **AT_OWNERKILN3 (study 2026-12-26, host sim only, nothing shipped; `docs/sim/AT_OWNERKILN3_STUDY.md`, data `docs/sim/data/at_ownerkiln3/`):** all-zones autotune on ownerkiln3 from cold with wizard settings, 11 levels x 3 brackets x 3 seeds, candling No: no trip in 198 rows; default and cone 04 to 8 end DONE "saveable on request" in 13 to 16 h (6 / 6 / 9 / 7 of 9 at default / cone 04 / 5 / 8, 3 of 9 at cone 1, 6, 10), the others refused at the 4 h dwell maximum or the 16 h limit (middle zone creeping -4 to -15 percent per 2 h against the 3 percent floor); entering set L first changes nothing. Gains match L (Kp 0.0184 / 0.0071 / 0.0192), cone 04 firing -0.05 to +0.09 / -0.03 to +0.08 / -0.20 to -0.08 in 11.7 h. **Best start: cone 5 (taken 957 to 964 C): 9 of 9, 13.6 to 15.2 h, 92 to 105 kWh; with a 5 or 8 C top-thermocouple step 6 of 9.** Cones 022 / 018 give automatic results whose cone 6 firings all fault (guard 4). Open: the middle zone's result has no loss curve and cone 6 stops at 1092 C in 16 of 21 nominal firings; a second-chance floor of 3 percent rising to 12 percent over 120 to 240 min accepts 61 of 81 rows (45 today), no e3q state or gate change, 14 runs shorter (decision: size S, not built). | `docs/sim/AT_OWNERKILN3_STUDY.md` |
| M | **C10G4 (built 2026-12-26 in the firmware, host simulation only, not on the kiln): a weak but healthy kiln whose zones sag together near their ceiling ends finished short instead of a guard 4 fault** (cone 10 on `ownerkiln3`, 9 of 9 rows, same second, heat off at the same time). `plateau_shape_ok_peers()` accepts a zone the fall or abrupt-stop clause refuses when its last two climbs are at most 0.25 C per 10 min below the peers' mean and not under -3.0, any abrupt stop is shared, and (review fix) none of its own four climbs exceeds 2.5 C per 10 min (sudden element loss on a climbing kiln stays a fault: 10 of 144 sudden-loss rows go back to a fault; the 9 target rows keep 0.54 C margin at 1.0 C noise). 0 of 128 fault, 96 g4climb, 96 slide, 216 width rows change from the review fixes. **Remaining:** (1) cost accepted: a slow common-cause loss shared inside the limits (14 of 120 lid rows, 12 of them `ownerkiln3` cone 10; 14 of 324 weak-element rows, 6 slow fades) ends finished short and not FAULTED: no next-start latch, DONE in the reboot record, no fault reason on the LCD; (2) one slow slide (0.05 C/min, zone 0, cone 6, noise 0.6) turns fault into finished short, thin margin; (3) after a short thermocouple dropout the neighbours back off one window earlier and 18 of 24 dropout rows still fault guard 4: the 20 minute sum cures 11 of them but also turns 5 slide rows into finished short, so it is not built (section 12.3); (4) the lead back-off that starves the laggard (study section 9) is untouched; (5) width set corrected 2026-12-26 (preset rows now scale with `RX_PWR_X`): finished 55, finished short 51, fault guard 1 86, guard 3 12, guard 4 1, unfinished 11; the preset rows were not rerun before C10G4; verify on the kiln at the next update. | `docs/sim/C10G4_STUDY.md` sections 11 and 12 |
| M | **G3PLANRISE follow-ups (guard 3 plan allowance for a zone without a model, built 2026-12-26, `docs/sim/G3PLANRISE.md`)** - built, review round done (only new setpoint maxima count, no allowance in an autotune run, faulted neighbours not counted, wiring tests): false guard 3 trips in 1000 host-simulation rows 77 to 0 WITH current sensors, 268 to 110 WITHOUT (the small, tube and no-tube presets still false-trip as on base). Cost without a current sensor: a weld in a zone that tracks its plan may not be detected for the rest of the firing (150 C/h to 800 or 1000 C, zone 2 weld at 300 C: 1636 s before, no trip now); such a zone may run 20 to 35 C above the moving plan for over an hour; guard 4, the Pico's S2 and K4 opening at the end of the firing remain; with a sensor the verdict is unchanged. Open: (1) weld detection without a current sensor (G3WELD-NOCT); (2) the remaining 110 false trips without sensors; (3) a host test that a normally finished firing opens K4; (4) target flash and kiln check, the all-zones autotune heat-up and guard 8 not re-measured (no kiln access in this package). | `docs/sim/G3PLANRISE.md` |
| L | **A wedged autotune engine** (task stuck, not a fault): after the 120 s backstop the heaters are off and the claims released, but the engine state stays all-zones, so new autotunes and firings of those zones are refused until a reboot; and `exec_halt_impl` waits without limit on the engine lock while holding the executor lock, so an engine stuck while holding its lock also blocks the executor tick and the backstop (the Pico guards remain). Needs a redesign of the abort request, not a small fix. | `docs/AUTOTUNE_ALL_ZONES.md` (E3o review fixes) |
| M | Guard 1/2 trips judged on a window that was mostly below the rail and closed on one tick at the rail remain (three `big_uncoupled@fitfail` trips, true no-progress shape at duty 1.0). Judging a window only if every tick was at the rail was measured and NOT shipped: it delays every real fault row by whole windows (half-power hold +900 to +1500 s, frozen noisy ramp +900 s) | `docs/sim/GUARD12_STUDY.md` |
| M | The shipped all-zones checkpoint stop decision (run estimate against the 16 h cap) never over-predicts a finishing run. On a kiln with twice the fitted heat capacity 12 of 18 owner-matrix rows now end with gains (8 before the Kp clamp, CKPT W 2026-12-21) and 6 still end at the 16 h cap without gains; the remaining lever is the settle time (parked, `docs/sim/ATSETTLE_STUDY.md`). The late look and a checkpoint-only fallback were measured and not built | `docs/sim/CKPT_ESTIMATE_STUDY.md`, `docs/AUTOTUNE_ALL_ZONES.md` |
| - | **Landed 2026-12-20 on a worktree branch, not yet on dev (package attime; host and sim only):** the all-zones autotune ramp follows the wizard max ramp (150 C/h fallback), default T_test max(0.70 x max, min(0.85 x max, 800 C)), the last 100 C of the climb at 150 C/h, tangent-L results keep their gains (the `ti_s < l_s` bound is for a relay-matched L only), an Accept-blocked run says in plain words what happened, start and live estimates re-fitted (owner nominal/fast/slow about 10 h, estimate 9.9 h), 1.5 h slack on the 16 h cap at the start only; the checkpoint stop rule is origin/dev's, unchanged; the e3q tables are unchanged (`check_e3q_shift_bounds.ps1 -Base origin/dev`: 0 loosened) | `docs/sim/OWNER_REAL_PRESET.md` phase 4 |
| M | Guard 1 false trip in the all-zones autotune settle at T_test 910 C on the Top zone of the owner_real nominal preset (heating but rose 0.81 C in 5 min, needs 2.5 C); a real run would end there. Not touched by package attime (guards) | `docs/sim/OWNER_REAL_PRESET.md` phase 4 |
| M | **Reduced, not closed (weaktop + endrule2/endrule3, real executor in review):** slow owner_real over-fire of cone 10. Slow plain cone 10 now +0.05 / +0.20 / -0.57 (was +2.18 / +2.45 / +0.34 with the rule off), modified slow C10RPL (150 C/h cool) +0.20 / +0.20 / -0.25 (was +1.15 / +1.15 / +0.08), slow C10COOL +0.18 / +0.20 / -0.61 (was +1.51 / +1.56 / -0.35); true field, firing-cone cones, through the tail. Open part: next row | `docs/sim/ENDRULE2_STUDY.md` |
| M | Still open after endrule2: (1) a zone that stalls in a ramp when no weak-zone rule is active (a one-zone kiln, or a laggard with no lead to back off) still gets a guard 1 trip instead of a short finish: the finish-short latch forms only on dwelling ticks; (2) the slow witness-look rows end with leads at +0.73 to +1.44 cone (production-sized and 20 min look) and slow cone 6 / C6PLST end with the top at -0.66 to -0.67; (3) the guard 1 deferral margin on slow C10RPL is 4.67 h used of 6 h | `docs/sim/ENDRULE2_STUDY.md` |
| S | Re-calibrate the start estimate constants (`AUTOTUNE_AZ_*_EXPECTED_S`, attainable rates 240 / 195 C/h) from the first real all-zones run on the owner kiln; the sim is about 3x faster than the real kiln | `docs/AUTOTUNE_ALL_ZONES.md` |
| M | Ride-through time limit (rtlimit): REMOVED by owner decision 2026-12-22 (no cap on thermocouple ride-through; a dead zone follows the nearest working zone for as long as needed; status bit 8 / "rtc" gone; host-tested) | `docs/SAFETY_CASE.md` blind-zone hazard, `docs/sim/RTFALL_STUDY.md` |
| M | Ride-through zones and the guard 3 current path (done 2026-12-20: CT-only tick for ride-through zones, g3gate) | `docs/SAFETY_CASE.md` guard 3 |
| M | Ride-through forced CT window (rtct): no window at copied duty >= the band top (0.95 default; 0.823 with min_off 10 s; none at all for timings that leave no band), so closed-loop firings that sit near full power through the ramp detect a weld only after the duty falls (4286 s medium / 11482 s large in the sim); at the production threshold floor 1.5 A the cone cost of the windows is within 0.06 cone at CT decay 10 s (one cell, owner-scale cone 10, runs +0.058 hot, above the 0.05 over-fire limit: open) and within 0.07 at decay 20 s | `docs/SAFETY_CASE.md` guard 3 (rtct) |
| M | Guard 3's CT gate for ORDINARY zones needs a whole-window-off stretch: arming is `commanded_duty <= 0 || relay_held_off` (thermal_guard.c), and relay_held_off is only set when duty*60 s < the 10 s min-on floor (duty < 0.167). At duty >= 0.167 the relay is off for 60(1-d) s per window (42/30/18/12/6/3/0 s at 0.3/0.5/0.7/0.8/0.9/0.95/1.0) but that never counts, and 90 s (30 wait + 60 sustain) would not fit anyway. Only a forced off stretch fixes it (done for ride-through zones, rtct); a healthy-TC zone is protected by its temperature path instead | `docs/SAFETY_CASE.md` guard 3 (rtct) |
| S | Single-zone relay autotune: current-sensor weld evidence during fully-off low windows (done 2026-12-20, szct: the engine opens guard 3's CT path alone whenever the relay was written off; weld caught in about 91 s instead of 620 to 1022 s) | `docs/SAFETY_CASE.md` guard 3 |
| S | Single-zone relay autotune whose low branch pulses with an off-stretch under the 92 s CT evidence time has no CT weld evidence: the low branch renders fully off only while (0.5 - d) x window < the 10 s minimum on-time, otherwise it pulses with an off-stretch of (0.5 + d) x window. At the default d = 0.35 the uncovered window range is about 66.7 s <= window < about 108 s (a 60 s window and a 120 s window are both covered); at a 60 s window any relay_d below 1/3 is uncovered. Guard 4 still catches a weld there | `docs/SAFETY_CASE.md` guard 3 |
| S | Single-zone relay autotune on a slow tubed kiln (about 3.5 C/min cold) stops on the guard 1/2 swing floor before it can measure; the all-zones autotune is unaffected. The climbing-window floor there is also 300 s on a tubed zone, and a cold step can raise HEATING_FAILED before the element is proven. | `docs/SAFETY_CASE.md` guard 3 |
| S | Single-zone relay autotune on slow tubed kilns: swing-floor extension studied, parked pending an owner decision on the slipped-thermocouple residual (code parked in commit `b5e385166`) | `docs/sim/SZFLOOR_STUDY.md` |
| S | STEP-method autotune steps whose duty renders fully off (the target-mode probe) get no current-sensor weld evidence | `docs/SAFETY_CASE.md` guard 3 |
| - | Guard 3 margin on tubed kilns without per-zone current sensors: NO CHANGE (coordinator ruling 2026-12-20, g3noct). Measured: the reading's post-heat-off rise scales with first response x pre-off rate, is gone by about 250-600 C, and is under 2 C on the real-rate rows (row C, CTOT 66000: no guard 3 false trip). Fast tubed sim rows (first response 221 / 301 s, full-rate holds) rise 43-55 C and still trip; the candidates cure only part (A 4 to 2 runs, B 8 to 4 of 8) and each delays a welded-relay verdict on a kiln with no other evidence (M6 +30 to +87 s, +161 s on a 50 % weld). Reopen only if a real kiln without current sensors false-trips: candidate is M6 with the measured pre-off rate, cap 40 C, tube declared only, with that weld cost. Zones with a per-zone current sensor are done (G3MARGIN) | `docs/sim/TUBE_LAG_STUDY.md` sections 9-12, `docs/SAFETY_CASE.md` guard 3 |
| M | Guard 4 drift trips on a very slow tubed kiln (sim row B, first response about 290 s): "heat off but temperature is not falling, more than 25 C above setpoint for 600 s" after a full-rate 90 or 120 C hold and after a 150 C/h ramp; a real overshoot of the reading above the band, not a guard 3 effect; the heat-off catch-up trips of a tube reading (`docs/sim/G4DRIFT_STUDY.md` rows 1 and 3) stay open | `docs/sim/TUBE_LAG_STUDY.md` section 11, `docs/sim/G4DRIFT_STUDY.md`, `docs/SAFETY_CASE.md` guard 4 |
| M | **g4ct (owner decision 2026-12-21, on dev when landed):** guard 4 drift grace by current-sensor class (sensor showing current: none; proven-live and no current: two windows; no proven-live sensor: the 10 minute grace; below-band relief needs measured current with a live sensor). Accepted cost: weld caught +600 s later without a proven-live sensor, 38 of 72 catch-up rows still trip. Pins in sim_tube_study (`part_g4ct_pins`). |
| S | Guard 1 false trip of a healthy slow tubed kiln at the gains around the `brtf6slow` pin: FIXED on this branch (g1ct, 2026-12-22, host-tested and sim-verified, awaiting the coordinator's landing): guard 1 stands down for a window in which the zone's own current sensor read at least 1.5 A for half the window's duty seconds, a valid comparable peer is within 35 C, the reading is at least 600 C, its window slope is at least -0.5 C/min and no peer reads 8 C or more over its own setpoint; 7 of 9 gain cells and three C10RPL slow rows (user x1, x1.5, built-in x1.5) now finish, fault detection times unchanged except the stated residuals. G1PEER 2026-12-23: the relief also passes for a zone between two valid peers whose nearer is within 50 C (the 36.4 / 35.5 C spread cell no longer trips; 0 false trips in 144 cells and 48 rows, 100 fault rows unchanged). Residual: a zone without a usable current sensor keeps the trip (follow-up: slope-based guard 1); a half-power element continues and ends in a guard 4 fault; a reading stuck 10 C under setpoint is stopped by nothing in 6 of 8 rows (dev too; the 2 slow-plant rows dev trips now finish, bounded +24 C); G1PEER review residuals: a thermocouple sliding low on a lagging zone now ends in guard 4 on the faulted zone 375 to 5775 s later instead of guard 1 on a healthy neighbour after 591 s (no over-temperature), a reading stuck 40 C low on the between zone ends in guard 4 at 600 s instead of guard 1 at 150 to 190 s (+11 C true peak), and the autotune relay path also receives the relief unmeasured; follow-ups: measure the guard 1 relief on the autotune relay path; extend the gain grid (kp 0.035, Ti 450, real-kiln-rate plant) and log per-window slopes before moving the -0.5 C/min slope gate; target stack/DRAM budgets measured unchanged (3440 B, 24866 B). | `docs/sim/G1SLOW_STUDY.md` |
| S | Other consumers of `sim_firing_eval` (e3q, witness, cool-down, autotune harnesses; named: `sim_autotune_ab.c`, e3q and m1 through `sim_autotune_fake_exec`, the bring-up guard trace in `sim_tube_study.c` near line 830, `test_sim_firing_eval.c`) still pair a reading with the previous tick's duty (the old order) (guard trace of reading k before the duty of reading k); only sim_tube_study firing runs use `cfg.trace_after_pid`. Making it the default broke `test_sim_firing_eval.c` 1647 (parity "duty sequence equals the pinned one") and 1435/1467/1470/1482 ("setpoint ... on the very next tick"), `test_sim_autotune_fake_exec.c` 108 and 184, `sim_autotune_m1.c` 1227/1268/1265 and many `sim_autotune_e3q.c` gate and shift-bound checks, because those tests pin the one-tick-late setpoint/duty order. Moving them needs re-pinning each, per harness. |
| M | Guard 4 drift on a weak bottom laggard released mid-ramp (found by weaktop, slow BRTF6, 2026-12-21). Sim: zone 0 at 1041.3 C against its setpoint 1094.2 C (53 C under, drifted over 46 C for 600 s), duty 1.00, at 5.29 h, 1.9 h before the end of the hold; the weak release alone (no heating end, no back-off) trips at the same tick, so it is the release on origin/dev, with the autotune gains Kp 0.0226 / 0.0227 / 0.0263, Ti 253 s (Kp 0.0189 / 0.0189 / 0.0219, Ti 238 s before). Would abort a firing in production; weaktop does not cause or change it. Closed by g4below (guard 4 below-band clock at the rail, `docs/SAFETY_CASE.md` guard 4, `docs/sim/G4DRIFT_STUDY.md`); residuals in KNOWN_ISSUES. | closed (g4below) |
| S | API clarity for trip state (landed on the dashclarity branch: `safety_tripped`, the safety page title; K4 is the existing `safety_relay_energized`, no `k4_closed` key; `docs/WEB_STATUS_KEYS.md`) | `docs/WEB_STATUS_KEYS.md` |
| S | Dashboard display of measured versus compensated temperature (landed on the dashclarity branch for the tiles, run card and lag banner; the graph and the other readings below remain) | `docs/WEB_STATUS_KEYS.md` |
| M | DONE (histlead, on dev when landed): history ring, `/api/history.csv`, the durable trace (FTR3, 26 B/sample) and both graphs store/plot the MEASURED temperature plus the lag lead; `z<N>_lead_c` columns appended; FTR2 files still read (lead empty, `temp_kind` compensated). Firing statistics and the run-quality headline stay on the controller value and are labelled so. Start refusal after a safety trip is plain text with the Clear Trip step | `docs/WEB_STATUS_KEYS.md` |
| M | Warning when a zone's measured current drifts from its stored normal (landed on the ctnormdrift branch: executor profile runs, `ct_drift`/`ct_drift_a` in /api/profile_exec, dashboard run card) | `docs/SAFETY_CASE.md` guard 3 |

### Blocked on hardware that does not exist yet

| Size | Item | Where |
|---|---|---|
| S | Time the firing abort (30 s) with a stopwatch during a real running firing — the 1.5 s staleness ceiling was bench-verified 2026-09-06 (`LINK_PROTOCOL.md` §8) with no firing needed | M6 |
| M | S9's welded-contactor escalation — by definition needs a welded contactor. **Checked 2026-09-03: SimFW cannot do this — SimFW itself no longer exists** (removed `8553244`, 2026-08-28; `firmware/UnitTestFw` took its place and is unrelated ESP32-S3 bench-instrument firmware — DAC/AD9833/OLED/PCF8575 — with no path to the safety processor's current-sense input at all). Even when SimFW existed, its own removal commit records that `ct_calibration` "needs the fixture to physically drive current into the CT" — S9 (`firmware/SaftyFW/src/safety_guards.c:363-389`) latches only on real `any_current_present`, gated by `in->context_valid`, `in->current_sensing_commissioned` and NOT `in->current_sensing_disabled`; that flag comes from the CT's analog current-transformer signal through `current_sense.c`, not a GPIO a simulator MCU could assert. What would actually be required: a fixture that injects genuine AC current through the CT sense loop while the K4 drive line is confirmed de-energized — i.e. a hardware jig, not firmware simulation — plus a CT actually fitted and commissioned (`ct_installed=yes`; this was `ct_installed=no` on the bare bench as of the checked date above). **Corrected 2026-09-18, then superseded the same day by the CT-summed-topology fix:** the board reads `ct_installed=1` (channel 2's summed CT fitted and calibrated, per `docs/COMPLETED_2026-10.md` "CT commissioning steps 0-6 closed"); `s_current_sensing_commissioned` used to require all three `k_ct_v_per_a` entries greater than zero regardless of topology — a deliberate decision at the time, but one that permanently blocked any SUMMED-topology board (only one CT, wired to channel 2) from ever reporting commissioned. It now instead requires `k_ct_v_per_a > 0` only on channels that are actually fitted for the board's topology (`config_store_current_sensing_commissioned()`, `firmware/SaftyFW/src/config_store.h`), landed together with masking `any_current_present` to fitted channels only (channels 0/1's idle ADC noise must not count) so the unclearable S9 latch cannot arm off noise. **S9's `TRIP_INEFFECTIVE` is now armable on this board for the first time** — this is a live change to the bench's safety posture, not only to source, once flashed: a welded-contactor exercise here can now actually latch S9, independent of the fixture-availability question above. | M4 |
| M | AP-fallback: verified end to end 2026-09-29 (`docs/BENCH_TEST_LOG.md` Test B). Remaining scenario: a router with deliberately-wrong static config (`docs/BENCH_HOTSPOT.md`'s bench hotspot provides the second AP); not run yet | M6 |
| M | **WEBAT (built 2026-12-24, host-tested, not kiln-verified):** autotune start form lists cones with temperatures in the selected unit instead of a raw box; the dashboard shows names, relay chips, currents, kiln config name and a read-only aux card while logged out (new OPEN `GET /api/dashboard_public`, display fields only) with a "You are logged out" line; no `/api/profile_plan?id=255` request during an autotune. | `docs/AUTOTUNE_ALL_ZONES.md` (WEBAT), `docs/WEB_AUTH_PLAN.md` |
| M | **HW changes:** relay status LEDs, distinct thermocouple-daughterboard connectors, I2C expansion connector -- the three `HW change` checkboxes under M1 own the detail. (LCD backlight control's flying wire is fitted and confirmed — see M1, closed 2026-09-04.) | M1 |
| S | **Blocking, before the MSP4031 touches J2 at all**: meter module pins 10/12 (CTP_SCL/CTP_SDA) at 5V — confirms or clears a hazard that can back-feed the SX1509/ESP32-S3 through the shared I2C bus. `DISPLAY_ST7796_PLAN.md` §4 | M1 |
| M | DEBUG header and GP16/GP17 access before A1 is soldered down | M0 |
| L | `GUARD_TEST_MATRIX.md` §3 — every enabled guard's real trip, safe-state power-on, sensor open-circuit, current-mapping commissioning | M4 |

---

## Where each kind of task is planned

| Plan | Owns |
|---|---|
| [`ROADMAP.md`](ROADMAP.md) (this file) | Milestone order, cross-processor dependencies |
| [`firmware/KilnFW/TODO.md`](firmware/KilnFW/TODO.md) | Main firmware: web UI, profiles, PID, thermal protection, storage |
| [`firmware/KilnFW/docs/PROJECT_STATUS.md`](firmware/KilnFW/docs/PROJECT_STATUS.md) | What in `KilnFW` is built vs. verified — the honest ledger |
| [`firmware/KilnFW/docs/UI_PLAN.md`](firmware/KilnFW/docs/UI_PLAN.md) | LCD + web UI usability/cleanup plan — no-scroll LCD audit, phone/tablet web audit, prioritized fix queue |
| [`firmware/KilnFW/docs/PID_EXPANSION_PLAN.md`](firmware/KilnFW/docs/PID_EXPANSION_PLAN.md) | Per-zone control-algorithm choice (Cohen-Coon rule, fuzzy-PID layer), cross-zone coupling measurement (RGA) and feedforward |
| [`firmware/KilnFW/docs/DISPLAY_ST7796_PLAN.md`](firmware/KilnFW/docs/DISPLAY_ST7796_PLAN.md) | Second LCD panel (ST7796/MSP4031) support, runtime panel auto-detection, display SPI async/DMA |
| [`firmware/KilnFW/docs/FLASH_BUDGET.md`](firmware/KilnFW/docs/FLASH_BUDGET.md) | The 16 MB flash: partition table, image size, what has been reclaimed |
| [`firmware/KilnFW/docs/DRAM_PSRAM_STATUS.md`](firmware/KilnFW/docs/DRAM_PSRAM_STATUS.md) | Internal SRAM reclamation — allocator threshold, stack sizing, PSRAM relocation |
| [`firmware/KilnFW/docs/WEB_UI_RESPONSIVE.md`](firmware/KilnFW/docs/WEB_UI_RESPONSIVE.md) | Browser UI across display sizes: token consolidation, shell layout, the responsive sweep |
| [`firmware/KilnFW/docs/ARCHITECTURE.md`](firmware/KilnFW/docs/ARCHITECTURE.md) | Tasks, priorities, owner-task queues, single-writer ownership doctrine |
| [`docs/SETUP_WIZARD.md`](docs/SETUP_WIZARD.md) | The whole-kiln setup wizard: step order, dependencies, which steps need heat or the owner, and where progress persists |
| [`docs/CT_ATTRIBUTION_VERIFICATION_PLAN.md`](docs/CT_ATTRIBUTION_VERIFICATION_PLAN.md) | Commissioning-time proof that each CT clamp is on the conductor the configuration claims, and that each zone's normal current is what it should be: the pass/fail/**inconclusive** verdict, its configuration fingerprint and staleness rule, where it is stored and surfaced, and what this ~4 W bench can and cannot ever determine |
| [`docs/LIVE_PROFILE_EDIT_PLAN.md`](docs/LIVE_PROFILE_EDIT_PLAN.md) | PENDING ONLY: bench verification on a non-heating firing, the firing-only list, the LCD Keep?/Discard bench case. Design and history: `docs/LIVE_PROFILE_EDIT.md`. Was: what is editable past/current/future, the fork-on-edit working copy, the end-of-firing prompt, the server-side bounds and the shared factoring that keeps both profile editors on one implementation |
| [`docs/HW_ABSTRACTION.md`](docs/HW_ABSTRACTION.md) | KilnFW `drivers/` layering into role directories, and the `firmware/hwAbstraction/` tree (interface/esp/pico/host) for both firmwares — M16 |
| [`docs/HTTP_HANDLER_OWNERSHIP.md`](docs/HTTP_HANDLER_OWNERSHIP.md) | KilnFW TODO.md Phase 5, opened and CLOSED 2026-09-22 (`c2b5fe9d`): the 4 live HTTP-handler read-path bypasses of `thermo_owner`/`kiln_io_owner` (`dashboard_http.c` x2, `ota_http.c` x2; the `diagnostics_http.c` hit was comment-only) now go through the owner accessors, enforced by `tools/check_no_handler_direct_driver_calls.py` |
| [`docs/HTTP_POST_OWNER_MIGRATION.md`](docs/HTTP_POST_OWNER_MIGRATION.md) | KilnFW TODO.md 10.14 "Web side": which action-taking POST handlers move off `httpd_worker`, and how (the owner replies before the slow part, or an async-request handoff), with the response contract unchanged. It also lists what is already deferred and what is not worth moving |
| [`firmware/SaftyFW/TODO.md`](firmware/SaftyFW/TODO.md) | Safety firmware, phases 0–10 |
| [`firmware/SaftyFW/docs/SAFETY_MODEL.md`](firmware/SaftyFW/docs/SAFETY_MODEL.md) | What trips, why, and the anti-nuisance doctrine |
| [`firmware/SaftyFW/docs/ARCHITECTURE.md`](firmware/SaftyFW/docs/ARCHITECTURE.md) | Tasks, priorities, core affinity, logging transports |
| [`firmware/SaftyFW/docs/HARDWARE.md`](firmware/SaftyFW/docs/HARDWARE.md) | The traced board, pin map, bench connections |
| [`firmware/SaftyFW/docs/GUARD_TEST_MATRIX.md`](firmware/SaftyFW/docs/GUARD_TEST_MATRIX.md) | Guard-by-guard test coverage and real-input reachability |
| [`firmware/SaftyFW/docs/CONFIG_REFERENCE.md`](firmware/SaftyFW/docs/CONFIG_REFERENCE.md) | Every safety tunable, its default, and whether getting it wrong is dangerous |
| [`firmware/SaftyFW/docs/COMMISSIONING.md`](firmware/SaftyFW/docs/COMMISSIONING.md) | How those values get set from the web GUI and persist on the safety processor across OTA |
| [`firmware/CommonFW/README.md`](firmware/CommonFW/README.md) | Shared `kilnlink` code, used by both firmwares |
| [`firmware/CommonFW/docs/LINK_PROTOCOL.md`](firmware/CommonFW/docs/LINK_PROTOCOL.md) | The wire, both ends — the contract neither side may break alone |
| [`firmware/CommonFW/docs/UPDATE_PROTOCOL.md`](firmware/CommonFW/docs/UPDATE_PROTOCOL.md) | Field updates for both processors: interlocks, one-password auth, ESP OTA partitioning |
| [`firmware/SaftyFW/docs/BOOTLOADER.md`](firmware/SaftyFW/docs/BOOTLOADER.md) | The RP2040 bootloader, flash layout and recovery mode |
| [`tools/PcTools/TODO.md`](tools/PcTools/TODO.md) | GUI, MCP, GPIO probe, debug and logging for **both** processors |
| [`firmware/KilnFW/TODO.md`](firmware/KilnFW/TODO.md) §§12–13 | M10's instrumentation: HTTP route-table cap, internal-DRAM low-water alarm, task-stack high-water reporting |
| [`docs/SAFETY_CASE.md`](docs/SAFETY_CASE.md) | The cross-processor safety argument: hazard list, guard/measure/accepted-risk mapping, residual risks, evidence classification (argued/host-tested/hardware-verified). Written 2026-09-04, still thin on hardware evidence — see its own §5 |
| [`docs/SYSTEM_ARCHITECTURE.md`](docs/SYSTEM_ARCHITECTURE.md) | The system level spanning both processors: end-to-end command/trip paths, the board-to-board interface, power domains and GND crossings, cross-processor boot/shutdown ordering. Written 2026-09-04 |
| [`docs/REPO_LAYOUT.md`](docs/REPO_LAYOUT.md) | The hardware/software reorganisation and its blockers |
| [`docs/SETUP.md`](docs/SETUP.md) | Fresh-clone setup: what is machine-specific, and how `tools/setup.ps1` handles it |
| [`docs/RELEASE_HARDENING_PLAN.md`](docs/RELEASE_HARDENING_PLAN.md) | PENDING ONLY (2026-10-09 trim; history in `docs/RELEASE_HARDENING.md`): release-duration soak (2), guard provocation and bucket C decisions (4), failure injection (5), cfg un-park (10). Was: What has to be true before this controls a real kiln unattended: coredump readback for the open `profile_executor` panic, a release-gate audit against this repo's own vacuous-pass history, long-duration soak with a machine-checked verdict, guard provocation on hardware split into what the 4 W bench can and cannot ever close, failure injection, OTA/recovery mechanics, and the first-firing checklist (**closed** — [`docs/FIRST_FIRING_CHECKLIST.md`](docs/FIRST_FIRING_CHECKLIST.md), blocker 8). Risk-ordered, remaining blockers marked. **Corrected 2026-09-17 roadmap-upkeep sweep: this row's "starts once `docs/KILN_PROFILES_PLAN.md` is finished" was stale** — the plan's own doc shows it opened 2026-09-16 and several BLOCKER sub-items already closed (e.g. `bfa60679`, Blocker 6's schema-downgrade-hazard sub-item), regardless of `KILN_PROFILES_PLAN.md`'s status; read that plan's own status line for what remains, not this gating note |
| [`docs/WEB_AUTH_PLAN.md`](docs/WEB_AUTH_PLAN.md) | Username/password and roles for the web GUI plus a numeric PIN for the LCD: an always-open Dashboard tier, `user` (start/stop only) and `administrator` (everything else), the full three-tier classification of all 140 HTTP routes, hashed and salted credentials in NVS, a fail-closed enforcement point with a mechanical route-tier check, an inactivity lock with a ten-second stay-unlocked prompt on both interfaces, and an E-stop-gated physical credential reset. Authentication ships defaulted OFF on both interfaces, so a field-upgraded board is unchanged. **Corrected 2026-09-17 roadmap-upkeep sweep: "Follows `docs/RELEASE_HARDENING_PLAN.md`" was stale — both plans opened the same day (2026-09-16) and have been landing concurrently since (route tiers, credential storage, LCD PIN entry, the web login surface, admin password/settings page, and the web-GUI inactivity lock all host-tested per `docs/WEB_AUTH_PLAN.md`'s own status line), not sequenced as this row claimed** |

**Software backlog state, refreshed 2026-10-04 (first written 2026-09-23, when every remaining box was hardware-gated):** the open software-adjacent items are now the `debug_reset` live verification after the kilnctrl MCP server restart (the "double ESP reset" bullet, `ROADMAP.md:1871`), the static-IP `dns`/`dns2` bench check (`ROADMAP.md:1892`), `persisted_count` going nonzero to 0 never demonstrated (`ROADMAP.md:1897`), the post-close `cfg` bench soak (row at `ROADMAP.md:65`: the NVS writers were removed and landed 2026-10-06; the pre-close soak passed 2026-10-05, `c39ab79c`), and two owner decisions (the guard-9/PC-link-watchdog startup gate, `ROADMAP.md:85` and `:1250`; the S8 rate guard: whether the armed 33.3 C/min stays acceptable on a real kiln, `ROADMAP.md:67`). Everything else is hardware- or owner-gated. Older state: every box in `firmware/SaftyFW/TODO.md` (26) and `tools/PcTools/TODO.md` (4, two duplicates) was hardware-gated. `firmware/KilnFW/TODO.md`'s remaining open items are the two "POST handlers should post commands to owner tasks" items (~lines 1950/1958, architectural, scoped not urgent per `docs/HTTP_HANDLER_OWNERSHIP.md`). **6A.3's guard-disable ack gate closed 2026-09-28 by owner decision: thermal protection gets no disable switch, ever, so the item needs no design.**

---

## The dependency spine

Four facts set the order. Everything else can be shuffled.

1. **The safety UART pins are swapped in `KilnFW`.** Until that is fixed the link
   cannot pass a byte in either direction, so every link-dependent task is
   blocked behind it.
2. **The wire contract is shared code.** Writing it twice guarantees the two
   copies diverge, so `CommonFW` comes before either firmware consumes it.
3. **The relay is the last thing to wire up.** Guards get built and host-tested
   against synthetic inputs before anything can physically open a contactor.
4. **The liveness rule cuts both ways.** Once the ESP refuses to heat without
   safety telemetry, a main board with no Pico fitted cannot heat either — so
   that switch is thrown deliberately, with a documented bench escape hatch.

---

## What is actually left

The milestones below are the detail. This is the honest short answer, because
after M0 cleared, "what remains" stopped being a code question and became
mostly a hardware-and-decisions question. Reviewed 2026-08-28.

- [ ] **COOLING (2026-12-26): LCD banner, device check, the last part of the cooldown.** Built and host-tested: web banner, progress bar, safe opening temperature setting ([docs/COOLING.md](docs/COOLING.md), [keys](docs/WEB_STATUS_KEYS.md)). The LCD banner is built and host-tested (LCD-COOL, `control/cooling_text.[ch]`, `ui_page_home_cool.c`, section in [docs/COOLING.md](docs/COOLING.md)). Pending: (1) a look at the LCD banner on the real panel after the next update (three lines fit, wording, the graph's smaller height, the watts line hidden while it shows); (2) a look at the web page and the settings field on the real panel after the next update; (3) the part of the cooldown below 305 C is not measured; (4) the estimate with the lid opened early on the real kiln. Not covered by one thermocouple (docs/COOLING.md): a slow drift under about 1.3 percent of the excess a minute, a slip to 60 percent, a dead thermocouple on a kiln slower than 0.1 per hour; kilns faster than 0.6 per hour get a false flag (text only). Open: a widened time for the early bias; an acceleration check would close the slow drifts.

- **Weak top zone (weaktop, 2026-12-20, built in the weaktop worktree, not yet landed).** Lead back-off (10 C above the lowest zone while a lagging zone holds the schedule) and the equal-miss heating end (lead excess >= laggard shortfall, cap +0.30 cone); finishes short, web notice only. Round 4 (reviewer round): lead lag judged against its own setpoint, plan-tail and per-tick judging, hottest lead, witness offsets in the heat work; size_6h and Top x1.00 are inside +0.35 on the leads now. Open: C10RPL +0.38/+0.39 (basis gap, KNOWN_ISSUES), slow cone 6 / BRTS6 / C6PLST Top at -0.35 to -0.40 (follow-up row below), the witness-extension row (+0.77 over the extended plan, ruling needed). `docs/sim/WEAKTOP_STUDY.md` sections 8 and 8.3.
- [ ] **Weaktop: measure the real kiln's cool-down constant.** After the first real firing, measure the kiln's cool-down time constant and confirm or replace `WZR_COOL_TAU_FRAC` (0.2) and `WZR_COOL_TAU_DEFAULT_S` (7200 s), which are sim-fitted ([WEAKTOP_STUDY](docs/sim/WEAKTOP_STUDY.md) 8.2). Measure the same firing's follow-up of a falling setpoint: the seconds a zone stays near its reading after the setpoint starts to fall, as a multiple of its stored dead time `ff_dead_time_s` (`WZR_COOL_TRAIL_LAG_MUL` 3.0, default 300 s `WZR_COOL_TRAIL_DEFAULT_S`, cap 40 C `WZR_COOL_TRAIL_MAX_C`), and the drop-to-tail-hold coast the forecast uses before a programmed tail hold (endrule3 round 3); both are sim-fitted and size the end's forecast margin.
- [ ] **Weaktop: check the reading-based shortfall against witness cones.** The rule measures the weak zone on its thermocouple; in the sim that overstates the ware's shortfall by 0.3 to 0.55 cone, so the +0.30 cap ends most rows. At the first real firing compare the weak zone's reading-based shortfall with its witness cone.
- [ ] **End rule v2 (endrule2/endrule3 landed on dev as 0549406b4; endrule4 in review, not landed).** Forecast through the programmed cool on both sides, cool started from the leads' commanded setpoint, WT-COOL gate removed; the extension of the end (item 3) was measured and dropped (no benefit under the +0.30 cap). [ENDRULE2_STUDY](docs/sim/ENDRULE2_STUDY.md). **endrule4 (2026-12-22):** the drop-and-hold over-fire (C6DHSC +0.30..+0.60) is fixed in the real-executor matrix: the rule no longer ends the falling drop segment before a rate-controlled cool (it skipped the programmed hold and started the slow cool from the peak), and with every zone a laggard the hottest one is the lead; review fixes: the drop is judged by the cooling predicate (RELAY_IO skipped), all-laggard lead needs two zones. 11 -> 5 of 48 outside +/-0.35 (not OK incl. faulted rows: 12 -> 6; slow x1 C10RPL faults before and after); left: the five slow C10 weak-top under-fires. Judging the drop's dwell (review MED-2) was measured and dropped (slow x1.5 C6DHSC top -0.38, C6IRED -0.40, lead cap on the first dwell tick); open exposure: small drop with a long hold. Open LOW-2: all-laggard forecast cools from each zone's own reading while the end target is the lowest (bias 0.4..0.7 cone, fix pushes fast x1.5 FSCG1 to +0.37, not applied).
- [ ] **LOW-4 (pre-existing, end rule): `wzr_cand_seen` is never cleared (partly fixed: candseen).** Fixed for an unreleased remembered zone: with a healthy lead present in the evaluation, a zone whose forecast heat work has reached the plan is a lead and leaves `wzr_cand_seen` (lag timing restarts on the drop = the hysteresis; one mask per tick). Host tests in `test_profile_executor_prestart.c` and `test_weak_release.c`. 48-row real-executor matrix: 7 rows move 0.01 cone or more, none worse than 0.01, faults and rows outside +/-0.35 unchanged; self-check brtf6slow unchanged. **Remains:** a released zone (`rel_mask`) that later becomes the hottest stays a laggard (it is committed as released and left out of the lead excess): needs its own decision, because a release also lifts its guards.
- [ ] **G1AT: guard 1 current relief during autotune heat-up (measured 2026-12-23, owner decision pending).** Never needed in 108 healthy sim rows; delays a stuck or sliding reading above 600 C by up to 9000 s and +300 C true. Kept on for now (a false stop of a healthy autotune on the real kiln is the known failure). Option: exclude autotune runs from the relief. Follow-up: give the autotune sims' guard mirrors the relief inputs. [G1SLOW_STUDY](docs/sim/G1SLOW_STUDY.md) section 13.
- [ ] **CAPG4: guard 4 aborts a slow kiln on a schedule it cannot follow (found 2026-12-23).** Finish-short part built 2026-12-23, reworked after two reviews (finshort3: same end second, label DONE with `weak_release.reason` drift_end, no trip, page notice that says the cause is unknown; only when the reading still climbs by at least 2 C, no peer is 150 C or more below and no peer is in thermocouple ride-through: 7 of 420 fault rows, was 46, all slides, 1 over-fired); the Start popup warning for a plan far above the stored models is built (startwarn, advice only, approximate: a stored model 10 percent off flips it). 11 of 59 small kiln changes hit the guard 4 end on the over-fast slow-kiln row at today's settings; they now finish short instead of faulting. Three families of fixes measured and rejected (guard 4 relief, rise bar, executor back-off), each hides a sliding thermocouple or a welded relay. [CAPG4_STUDY](docs/sim/CAPG4_STUDY.md), `docs/KNOWN_ISSUES.md`.
- [ ] **CAPG4-STALL (owner question): a guard 4 end with a zone at its rail and not climbing (under 0.2 C/min): keep as a fault (today) or finish short.** finshort2 keeps the fault because a non-climbing zone at full power is a sensor, element or true-stall case. [CAPG4_STUDY](docs/sim/CAPG4_STUDY.md).
- [ ] **LEADBACK: a finish-short verdict is deferred while the lead back-off withholds heat (round 3, four reviews, built 2026-12-27, host simulation, not kiln-verified).** Second review closed: the over-fire end at 0.30 cone while the firing waits (H1), a reading gap of more than 60 s only restarts the clocks, at most 3 times (H2), the rules also judge in a hold stopped by the ramp lock (M1), the thermocouple hint stays after the end and the dashboard line only shows while climbing or waiting (M4), the log text names the true reason, event 11 once per deferral. Third review closed: after a pause the clocks wait as long as the zone climbs (the mean of the last 5 minutes of each hour at least 10 C over the mean of its first 5 minutes) instead of the 3 h cap, which had ended six healthy `ok3` pause rows while the kiln was still 100 to 200 C under its old temperature (HIGH 1; a thermocouple drop does not end the wait, and guard 4's drift end does not end a kiln that still climbs after a deferral: fourth review); the 0.30 cone end and the 12 h end have their own reasons and plain texts on the page and the LCD (M2); the over-fire look also runs while the clocks wait (L1); no deferral when the schedule maps to no cone set (L2); a live plan edit clears the hourly heat-work sample (L4); one shared "waiting" function (L5). Open: (1) accepted limits `large_wt85` cone 10 zone 1 slide 0.1 from 1000 C +3.16 cone and `ok3` cone 04 step +0.78 cone, and a misread zone is over-fired more than on origin/dev (misread table); (2) guard 4 does not watch a zone again that stays far under its setpoint after the deferral; (3) rows `PAUSE-NEARLIMIT`, `ONEZONE-G1-LIMIT` and `PIDSEED-CLIP` below. [LEADBACK_STUDY](docs/sim/LEADBACK_STUDY.md) Round 3 third review.
- [ ] **PAUSE-NEARLIMIT (built 2026-12-27, host simulation, not kiln-verified; study [PAUSELIM_STUDY](docs/sim/PAUSELIM_STUDY.md)): round 6 built (fourth review: H1 guard 4 allowance ends only inside the band or with the full old reading back; known costs: `ok3` 0.93 power with a 90 s pause at 1114 C ends short at 23.1 h, power 0.88 with 60 s at 1100 C ends short) after round 5 (third review closed: the resume keeps the PID integral of a kiln at its limit, `exec_resume_keep_integral` in `profile_executor.c`; `pid.c` unchanged; fine grid 48 + 106 rows, 0 faults). Round 7 built (fifth review: H1 one-zone wait only under the old reading, the 0.30 cone look after a put-off end, M1 mask, tests, M2 documents). Open: ten 20 s pauses 5 minutes apart at 1100 C end 2.3 cones short (guard 4's plateau end, not the stall end; 5 or 8 pauses finish); a pause of 100 s or more at 1100 C and 90 percent power costs about 7 h (3 C per hour; LEADBACK is the lever); a slide of 0.3 C per minute found 0.6 to 0.8 h later; a pause of 300 to 600 s begun 5 to 10 minutes into a mains dip still ends a healthy one-zone firing in guard 1: the kiln has fallen to its new level during the pause and the sag rules want to see it fall after it (a fix was measured and not built, it finds slides later; G4SEED_STUDY 10.8, third review). **The second of PAUSE-NEARLIMIT and INTBAND to land must re-check:** INTBAND (`pid.c`, `clear_range_c`) keeps the integral between `pid_range_c` and `clear_range_c` for zones without a heating model; `exec_resume_keep_integral` restores the stored integral only while the reading is inside `pid_range_c` and stops 5 C inside it, and relies on `pid.c` clearing it outside that range. Re-run the PAUSELIM rows (`docs/sim/data/pauselim/round5/gate5.py fine90 ten`) and `test_pauselim_keeps_integral_at_limit` on the merge, and decide whether the restore band should follow `clear_range_c` for no-model zones.**
- [ ] **G4SAG-C10 (partly fixed by G4WORN 2026-12-29: the stored gains at full power on cone 10 now finish, 27.2 h, cones -0.39 / +0.21 / -1.32, seeds 1 and 2; at 95 % power they end finished short, -3.1 / -2.4 / -3.9; see G4WORN-STEEP for what still faults).** Older text: **G4SAG-C10 (device bug, same on origin/dev): the owner's kiln model with the stored gains (Kp 0.0371, Ki 0.0001, Kd 0.7476, no model) still faults on guard 4 in cone 10 (30 of 30).** All three zones fall 3.8 to 4.9 C per 10 min at the rail at about 1150 C, steeper than the -3 C floor of the plateau ending, so it is kept a fault; the kiln cannot reach cone 10. The cone 6 case (8 of 29 under noise seeds) is fixed by G4SAG (the plateau ending accepts a stalled kiln, three seed rows in the self-check). Entering the log-derived settings gives 0 of 90. **Limit found by the G4SAG review (M5, host simulation):** `ok3_3z` with the stored gains at 92 / 90 / 88 percent element power still ends in a guard 4 FAULT at 10.05 / 10.53 / 11.29 h (about -7 cones; zone 2 climbs 4.60 1.70 -1.64 -2.30 C per 10 min at 92 percent, so the stalled clause's bound 1.25 does not hold); 98 / 96 / 94 percent finish. Cone 10 with the stored gains also faults (last climb -4.12, under the -3 floor). The bound is fitted to the seed rows, not measured on a family of kilns. [G4SEED_STUDY](docs/sim/G4SEED_STUDY.md) section 7.
- [ ] **G4SAG-PREQUAL / G4SAG-WAIT (built, host simulation, not kiln-verified, not on the kiln): pending only the first watched firing.** Decided, no change: a newest 10 minute fall under 1.5 C stays a fault on a one-zone kiln (it looks like a slowly sliding thermocouple), so 4 of 52 dip rows still end in guard 1 (`ok3_1z` -15 % at 30000 and 41500 s, -10 %/10 min at 41500 s, `own2_1z` -15 % at 40000 s); a thermocouple slip of 10 to 14 C on a small one-zone kiln over-fires by +0.35 to +0.71 cone with or without the mark, and keeping the mark through heater steps under 15 C is not taken because it ends the healthy small kiln with 8 C heater steps at -1.26 instead of -0.35. [G4SEED_STUDY](docs/sim/G4SEED_STUDY.md) 10.7 and 10.8; KNOWN_ISSUES M6.
- [ ] **ONEZONE-G1-LIMIT (device bug, same on origin/dev): a weak one-zone kiln with heater steps in the reading still ends in a guard 1 FAULT.** `ok2z1`, cone 04, 80 percent power, with and without current sensor: with 8 C steps the end is a fault at -0.72 cone (dev -0.97), with 15 C steps a fault at -1.33 (dev -1.33); without steps the kiln finishes short. Cause: the plateau history (`plateau_hist_tick` in `profile_executor_plateau.h`) takes the reading with its steps, so a change of the relay pattern looks like a fall and the fall limit of -1.0 C refuses the finish-short end; the guard 1 window is corrected for steps, this history is not. Not worse than dev; the owner rule is that a weak kiln finishes short. Next: correct the plateau history for the steps the guard sees (the same give-back), measure on the rows above and the one-zone matrices of [ONEZONE_G1_STUDY](docs/sim/ONEZONE_G1_STUDY.md).
- [ ] **ONEZONE-G3 (built in package G3OWNRES, host-simulated): one-zone catch-up rule.** One-zone ok3z1 cone 04: guard 3 trips dev 8 of 16 healthy rows, now 1 (a rate path trip with 3 C noise, 60 s window, 20 s minimum on-time, 7229 s). Open: that rate path trip (the rate path needs its own bound while the rise decays, with tests); a sensor on the zone keeps today's verdict.
- [ ] **G3NOMODEL (catch-up, no small rule):** a zone with no stored model (bench gains, ok3 B, cone 04 and 10, 1360 and 1420 s, rate path) shows the same tube catch-up, 2.5 C/min with the node near 70 C. With no known full-power rate nothing separates it from a weld by size; no small rule was found. Needs a model for such zones (or FFBOUND) first.
- [ ] **C10WEAK: lead back-off 10 -> 5 C, parked.** Brings the four slow cone 10 weak-top under-fires (-0.53 to -0.62) inside the band (48 of 48), +0.6 to +1.4 h on slow plants. Not applied: 9 times more back-off flips (needs a wider hysteresis), the 6 h guard 1 deferral used up on two rows, and it sits next to CAPG4 aborting values. The constant change with its unit tests is kept unapplied as `docs/sim/data/c10weak_backoff5_unlanded.patch.txt`; the harness has RX_NOISE and the LEADSW / G1DEFER lines for it. Do after CAPG4 is decided. [C10WEAK_STUDY](docs/sim/C10WEAK_STUDY.md).
- [x] **STUCKHOLD: detector for a reading stuck under setpoint in the peak hold: measured 2026-12-23, none found** (peer duty sign too small, inverted by the weak-zone back-off on slow plants). The G12-01 hold rows stay an accepted limit. [STUCKHOLD_STUDY](docs/sim/STUCKHOLD_STUDY.md).
- [ ] **Weak zone crawling under 0.15 C/min in the last ramp (guard 1 crawl on slow C10RPL), mirror-only improvement, NOT closed (endrule3: the cool-side guard changes were inert; false trip in the cool is WT-COOL-G12).** With the WT-COOL gate removed the rule manages the weak zone and ends the firing itself; the modified slow C10RPL (150 C/h cool; the catalogue row is a free cool) now ends at 33.23 h with 0 trips before the end and at most 1 over the whole run (guard 2 on the top in the programmed cool, WT-COOL-G12; was 9, first guard 1 at 30.73 h). The case with no weak-zone rule active stays open in the row under the closed 'Slow owner_real variant' line.
- [ ] **Weaktop follow-up (next package after weaktop lands): extend the end when the leads sit on plan and a laggard is more than 0.35 cone short.** Split the miss in the other direction, capped at +0.30 cone and bounded in time. Evidence at the 100 C back-off span (docs/sim/WEAKTOP_STUDY.md 8.4): slow cone 6 top -0.45 with the leads at -0.32 / +0.01, slow BRTS6 top -0.38; the rule never fires there.
  Pre-existing, found there: guard 4 on a laggard held 35 C below its setpoint (slow BRTF6), guard 1 on a very slow Top laggard (slow C10RPL) and guard 5 at a 1300 C plan peak equal to `max_temp_c`; see WEAKTOP_STUDY.md section 8.1.

**The bench changed on 2026-08-28 and several long-standing "theoretical"
items became live.** The heating elements are now PHYSICALLY CONNECTED. Every
statement anywhere in this repo that reasons from "relays may be activated but
nothing will get warm" is now false, and that assumption is load-bearing in
more places than it looks.

Two consequences that need to be read together:

- **The fixture is limited to 80 °C, and that is a property of the FIXTURE,
  not of the kiln.** It is currently enforced by `max_temp_c = 80` on all
  three zones (set live over `/api/zones`, previous config saved). This is a
  TEST THRESHOLD and must come out before a real kiln — `SaftyFW/TODO.md`
  phase 9 already carries "confirm no test threshold was left in place", and
  this is now a concrete instance of it, not a hypothetical.
- **Only ONE processor is enforcing that limit.** The safety processor's
  `abs_max_temp_c` reads `set: true, value: 0`, and 0 on that field means
  *never trip*. **(Corrected 2026-09-15 roadmap claim audit: this 2026-08-28
  snapshot is superseded by work recorded higher in this file —
  `safety_ceiling_sync.c` pushes the ESP's configured ceiling to S1 on every
  link-up tick, and `c99356f8` makes that an exact hard cutoff with no added
  headroom, bench-verified in both directions. The present live value is a
  hardware reading this audit was not permitted to take.)** So the independent overtemperature guard is not armed, and the
  ceiling is enforced by the same processor that commands the heat. Note the
  reporting trap that hid this: `/api/readiness` says "all 58 safety
  parameters have values", which counts a zero as a value — the field next to
  it, `commissioned`, says `false`. Setting a Pico-side ceiling is offered and
  awaiting the owner's number.

**Blocked on you — mostly answered on 2026-08-28.** Six of the nine questions
that stood here were answered in one message, and the answers were largely
*"the operator should be able to enter that"*, which converted them from
questions into [M12](#m12--commissioning-the-operator-can-actually-do--opened-2026-08-28).
Summarised, because the answers matter beyond the milestone that implements
them:

- **An uncommissioned safety processor must NOT grant heating enable.**
  Unqualified NO. It grants it today, which is the only reason the bench can
  heat, so M12 lands this one **last** — see that milestone's ordering note.
- **Kiln maximum temperature** is entered on a safety web page, and feeds
  `abs_max_temp_c`. **Thermocouple maximum is inferred from the thermocouple
  type**, not asked for.
- **Every relay is rated for 100% duty and inrush is negligible — the board is
  designed for it.** This closes the SSR-vs-contactor-coil question and the
  2 A/125 VA duty-window check outright.
- **Breakers are assumed sized for the full kiln load at 100% duty.** Instead
  of per-zone element power, the operator enters maximum expected kiln power
  on the safety page, and the zones page gets a button that measures each
  zone's normal current by energizing them one at a time. That measurement is
  then used at runtime to check each CT is on the zone it is configured for,
  and to warn when it is not.
- The twelve stale `display_*` MCP tools were left to my judgement: delete.

All three items once listed here as still unanswerable are now closed: physical
zone arrangement (owner-confirmed 2026-09-03), the deferred S8 sanity rate
(decided 2026-09-05 — see the table above), and `hardware/UnitTestFixture/`
(owner said KEEP, 2026-09-05). **Scope firmed up 2026-09-05: `UnitTestFixture`
is a control device only** — a PcTools/MCP surface driving its I/O expanders
to flip relays, for shorting/opening thermocouples, opening heater
connections, and simulating SSR lock-ups. It stays excluded from the HAL
boundary and the `drivers/` reorg (M16/`HW_ABSTRACTION.md`). See
`docs/UNIT_TEST_FIXTURE_STATUS.md` for the relay inventory, wire protocol, and
the MCP control surface.

**Blocked on hardware that does not exist yet.** All of this is scripted and
waiting, not unwritten:

- `GUARD_TEST_MATRIX.md` section 3's trip rows and S9's welded-contactor
  escalation: see the "Blocked on hardware that does not exist yet" table near
  the top of this file (M4 rows) and M4's checkboxes; not repeated here.
- CT hardware: split-core current transformer probes, 1 V output at full
  scale (amp rating = full-scale value); no coupling/isolation transformer
  is used. See `docs/CONTACTOR_FEEDBACK_OPTIONS.md` §7.
- Link-staleness *timing* — the 30 s firing abort only. The 1.5 s ceiling was
  bench-verified 2026-09-06 (`firmware/CommonFW/docs/LINK_PROTOCOL.md` §8):
  `debug_reset(peer="pico")` silenced telemetry and the device log recorded
  the fault firing at the coded 1500 ms threshold (observed at 2250 ms of
  silence, within 500 ms poll-granularity slack), self-clearing on the next
  good frame. The 30 s abort needs a real running firing to observe and is
  still untimed.

**Genuinely still software, and doable without you or the fixture.** This is
now a short list, which is the point:

- **Display power (brightness/idle-timeout/keep-on-while-firing/display-on-
  error), 2026-09-04.** New feature, not an M11 reopen — see
  `firmware/KilnFW/docs/UI_PLAN.md`'s "Display power" section for the full
  writeup. Pure decision core + persisted settings + HTTP API + settings-page
  UI are built and host-tested. **Brightness is no longer inert
  (`be02d34`):** the flying wire (GPIO15 → panel pin 8) is fitted, owner-
  confirmed by meter, `KILNCTL_BACKLIGHT_PWM_ENABLE` now defaults on, and ON
  duty is driven from the operator's brightness setting rather than a
  Kconfig constant — not yet confirmed by meter/eye that the panel actually
  dims, that's the next check. `keep_on_while_firing`/`display_on_error` now
  default **true** (`f028e2f`, owner decision from a real finger on the
  glass), so both are already right the day a timeout is chosen. The
  `screen_idle.c`/`lvgl_port.c` touch-swallow/timeout hookup landed the
  same day (`7fc17cc`), bound to real producers — the executor for
  `firing_active`, the RP2040 DIAG trip for `error_active`. Review then found
  both producers too narrow (`192eb7d`): keep-on-while-firing blanked the
  screen mid-autotune, since autotune holds relay authority with the executor
  IDLE, and display-on-error missed the ESP's own guard aborts, which never
  touch the RP2040's `diag_state`. Both widened. The 1-minute timeout is
  hardware-verified via `touch_get_state()` ("screen on" → "screen blanked"),
  as is NVS persistence across a reboot. Wake-on-touch, first-touch-swallow
  and error dismissal still need the owner's finger.
- **`screen_idle` held its own lock across the producer reads, 2026-09-04
  (`7a8594d`).** The policy tick called `dashboard_get_status()` (five
  MAX31856 SPI bursts), `kiln_io_owner_command_read()` (blocks up to 200 ms on
  another task) and four interrupts-disabled heap walks at 20 Hz, all under a
  lock the LVGL task takes on every tick and touch — against the module's own
  documented invariant. Reads moved outside the lock and throttled to 1 Hz,
  policy now reads a cached snapshot; five mutation tests, all red.
**Closed 2026-08-27 through 2026-09-04, no longer open** — DRAM/stack
reclamation, PID Cohen-Coon/fuzzy-layer landing, SNTP sync, the first
hardware coupling-matrix/RGA measurements, the withdrawal of coupled/Ki
adaptive-tuning hardware clearance (harvest-layer defect), the shelving of
dynamics-from-ramps, ramp assist landing end to end (default OFF, gated on a
real cone-temperature firing — see the GATED table below), a round of
relay-autotune/measurement-tooling/web-UI hardening, and the fuzzy-PID A/B
campaign's discovery-and-fix-and-second-discovery (`8906686` then `778ad64`,
see [Blocked on you](#blocked-on-you--nothing-in-the-code-can-answer-these)
for the resulting owner decision) plus the 2026-09-04 safety-case/guard-
coverage hardening pass (27 payload-decoder fuzz targets, S3/S4/S10/S9
coverage, `SAFETY_CASE.md`/`SAFETY_MODEL.md` corrections, and
`wire_protocol_fingerprint_check.py`). Full postmortem detail for all of the
above:
[`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#what-is-actually-left-closeout-narratives-moved-2026-09-04).

**What is currently GATED, and on what** (the short answer for planning):

| Item | Gated on | Where |
|---|---|---|
| DRAM/PSRAM allocator-threshold work | A full soak (cold firing through cooldown) plus a Pico OTA relay-path measurement that has never been taken | `DRAM_PSRAM_STATUS.md` §5/§6/§9 |
| Second LCD panel (ST7796/MSP4031) | The physical panel, and its pre-power STOP-block 5V I2C hazard check before the module ever touches J2 | `DISPLAY_ST7796_PLAN.md` §0/§4 |
| Ramp assist default (OFF → ON) | A real firing at cone temperatures — everything measured so far is bench-range (0–80 °C), well below where the cone table's heat-work weighting matters | `PID_EXPANSION_PLAN.md` §7 |

**Two operational facts a future session must not miss (verified by READING
THE BOARD, 2026-09-04 — not inferred from commit messages):**
- **Both zone-config migrations are ALREADY on the live board and have already
  run against its real config.** `GET /api/zones` returns
  `ease_off_window_mult: 2.0` and `approach_rate_cap_c_per_hr: 0.0` on all
  three zones; `GET /api/status` reports `fw_build: Sep 4 2026 14:53:53`.
  This was NOT deliberate: an agent authorised to flash while diagnosing a
  watchdog reset built from a shared working tree carrying another session's
  in-progress schema work, and the v16→v17→v18 chain rode along. It landed
  correctly — v16→v17 carried the prior global `ease_off_window_mult` of 2.0
  verbatim to every zone (the intended default; had it been left at 3.0 by the
  withdrawn A/B, every zone would silently have inherited 3.0), and v17→v18
  added the cap at 0/uncapped. PID gains, plant models and the 80 °C ceilings
  are intact. Note `d800a60`'s own commit message says it stayed unflashed —
  true of *that agent*, and wrong about the board. **Read the board.**
- **The accidental flash briefly broke every preset apply**, because the
  firmware emitted `approach_rate_cap_c_per_hr` while `zones_http_client.py`
  had no POST mapping, so `load_config_preset` refused rather than risk
  silently zeroing it — correct behaviour, and the reason the board still sits
  on the `fuzzy_ab_strength50_20260903` arm preset rather than the baseline.
  The mapping landed in `d800a60` (`z%u_approachratecap` /
  `_PRESET_ZONE_OVERRIDE_FIELDS`), so the tree is whole; a long-running MCP
  server started before that commit will still refuse until restarted. The
  trap for the next flash: never flash a build carrying the GET half without
  the matching client POST half. `7afd2e6`'s flash-provenance guard now
  refuses when the dirty tree touches config-schema files, which is what
  should have stopped this.

**What is done and should not be reopened:** the link itself, the wire
contract and its two independent version numbers, the PC-link acknowledgement
convention, every guard's input plumbing, and the instrumentation that now
reports DRAM, stack and link health. See the decisions table at the foot of
this file before re-litigating any of them.

---

## M0 — Unblock the link · *the only milestone with no alternatives*

Owned by [`firmware/SaftyFW/TODO.md`](firmware/SaftyFW/TODO.md) phase 0.

- [x] **Link confirmed working end-to-end (2026-08-23).** The bench
      measurement found the byte actually died on baud mismatch, not idle
      level, framing or opto polarity: the TCMT1109 optocoupler pair then
      fitted could not switch fast enough for 115200. Walking the rate down
      settled on 9600, hardcoded on both sides at the time, and
      `safety_get_status()` returned live telemetry. **That optocoupler pair
      was replaced by a non-inverting digital isolator (U6) on 2026-08-25;
      the 9600 figure was a property of the retired parts, not of either
      firmware, and the baud sweep is now complete — see
      `KILNCTL_SAFETY_BAUD_RATE` in `KilnFW/App/drivers/Kconfig` for the
      committed value.** See `firmware/KilnFW/docs/SAFETY_LINK.md` "Transport"
      and `firmware/SaftyFW/docs/HARDWARE.md` §1.
- [x] Tier 0 pin test settles ESP TX/RX by measurement (`HARDWARE.md` §1) —
      moot as a separate step: the Pico is attached and the link carries live
      telemetry both ways (`safety_get_status()` returns fresh frames,
      `tx_dropped 0`), which settles TX/RX by observation rather than by
      probing pins
- [x] ESP TX/RX GPIO assignment and pull-up fixed in code, docs corrected,
      `UART_PROTO_MSG_BROADCAST` added, stale netlist removed, bench path
      decided (Debug Probe SWD + UART bridge on GP16/GP17) — all 2026-08-16
- [ ] DEBUG header and GP16/GP17 access provided before A1 is soldered down

System-wiring decisions gating any bench trip test (not firmware work) are
recorded in the decisions table below, with reasoning in
[`firmware/SaftyFW/docs/HARDWARE.md`](firmware/SaftyFW/docs/HARDWARE.md) §3/§5.

## M1 — Tooling that makes everything after it cheaper

Owned by [`tools/PcTools/TODO.md`](tools/PcTools/TODO.md). Worth doing early precisely
because it is what turns later hardware questions into a script instead of a
soldering session.

- [x] **Known-good config presets, so a test always starts from the same
      board** (owner request, 2026-08-28): factory-default then load a named
      config as one step, so a run is reproducible instead of depending on
      whatever the last session left behind. Presets live as DATA under
      `tools/`, never compiled into firmware — the bench fixture's 80 °C
      ceilings must never be capable of being left behind in a real kiln build.
      **No longer scoped to KilnFW-side config:** the safety-parameter write
      path is trustworthy now (SET_PARAM/COMMIT_CONFIG confirmed by a live
      read-back), so a preset carries a `"safety"` section written over
      `POST /api/safety/commissioning` by `safety_cfg_http_client.py`, with
      `load_config_preset(safety_host=...)` reaching it. Applied for real to
      the bench 2026-08-28: `tc_source`, `tc_placement_mode`,
      `abs_max_temp_c`, `mains_voltage_v`, `tc_type`, `max_rate_c_per_min`,
      `borrowed_zone_index` all committed and confirmed by read-back.
      **What is left is hardware, not software:** `ct_channel_map[0..2]`
      states which relay each CT is clamped around, and no CT is fitted on
      this bench (M5), so it has no measured truth. Committing a guess would
      clear `calibration_missing` and make the safety processor report itself
      COMMISSIONED on a mapping nobody verified, so the assumed identity map
      sits in a separate `"safety_ct_channel_map_backup"` preset section that
      applies only on an explicit `use_ct_map_backup=True`. Readiness still
      reports "Safety processor commissioned" as not-done, correctly, until
      the CTs are fitted and the zone current-sweep derives the real map
- [x] **Live-bench regression suite built on that preset** (2026-08-28):
      `tools/PcTools/tests/bench_fixture_session.py` +
      `tests/conftest.py` turn "start from `bench_fixture.json`, confirmed
      loaded" into a pytest fixture, and
      `tests/test_live_bench_firing.py` runs a real, bounded (45 °C, ≤80 °C
      ceiling checked four independent ways) firing attempt through the same
      `POST /api/profile_exec/start` the dashboard's Start button uses. Ran
      green against the live bench 2026-08-28, 4/4. **What it proves today:**
      the start endpoint accepts (the gate is downstream of
      `profile_executor.c`), and with the safety processor not commissioned
      no relay ever energizes and `safety_heating_enabled` stays false — a
      regression test for `commissioning_gate.c` working, not for it
      existing. The test branches on the board's own live verdict, so the day
      the CTs are fitted and the sweep commits a measured `ct_channel_map` it
      begins exercising the real heat path with no edit. Skips entirely
      unless `KILNCTRL_BENCH_HOST` is set; no mock stands in for the board
- [x] Live-bench **step and PID-tuning** regression tests
      (`tools/PcTools/tests/test_live_bench_tuning.py`), on the same harness —
      green against the live bench 2026-08-28, 4/4 in 6m10s. A closed-loop
      setpoint step (35 → 45 °C on zone 0) with the PV trace sampled at 2 s,
      and the open-loop step autotune (`autotune_engine.c`'s
      `AUTOTUNE_METHOD_STEP`) driven end to end through
      `/api/autotune/{start,abort}` under a 300 s budget. **What it proves
      today:** the start is accepted, the engine steps, and with heat refused
      PV is flat (−0.03 °C over 61 s, no relay ever closed) and the engine
      aborts itself with *"response too small to fit (trace flat or
      noise-dominated)"* — the correct verdict, said out loud. Also a
      negative test that a second concurrent autotune is refused
      (`begin_run_locked()`). `/api/autotune/accept` is never posted: a
      regression test must not retune the bench.
      **Superseded 2026-08-29 — the flat trace had two causes, and both are
      now fixed.** The first was K4: nothing in the firing path ever asked
      for heat enable (`heat_enable.c`, above). The second was found the
      moment the first was: zone 0's `heater_window_ms` was 2000 ms against
      the 10 s minimum on-time, so `heater_output_duty()` quantized every
      on-time a duty could compute to OFF. Autotune commanded `step_duty
      0.4` for 40 minutes and the relay never closed once — the "response
      too small to fit" verdict was correct about the trace and said nothing
      about why it was flat. With the window at 60 s the same run measures
      relay 1 closing for **24.0 s of a 60.9 s period (duty 0.394 against a
      commanded 0.40)** and PV climbing ~2 °C/min — and the step **completed
      with a model for the first time**: `state=done`, `model_valid=true`
      after 390 s / 39 samples, PV 31.9 → 45.0 °C, fitted `K = 32.95
      °C/duty`, `tau = 166.9 s`, `dead time = 36.9 s`, SIMC proposal
      `kp = 0.0343 / ki = 0.000206 / kd = 0.633`. The gains were **not**
      accepted, on this bullet's own rule. This bullet's "what it proves
      today" describes the old, heat-refused behaviour and is superseded by
      the run above. The relay-feedback method is
      **not runnable on this fixture at all** —
      `AUTOTUNE_RELAY_SETPOINT_HEADROOM_C` (50 °C) under an 80 °C ceiling
      admits only setpoints below the bench's own 35 °C ambient
- [x] **Live-bench verification pass, 2026-08-29** — step tuning, PID tuning,
      zone interaction and a full profile firing, each turned from an
      observation into an assertion, plus the cooldown gate that lets them run
      back to back honestly.
      **The gate:** `BenchSession.wait_for_cooldown()` +
      the `cold_bench` pytest fixture. The target is derived from the board's
      **lowest live cold-junction reading** plus a tolerance, not hardcoded —
      the room here runs around 100 °F and a 25 °C gate would never open. It
      raises on budget expiry rather than proceeding onto residual heat, and
      its policy is split into two pure functions with negative tests
      (`tests/test_cooldown_policy.py`): no cold junction refuses rather than
      defaulting, and **NaN is not cool**. Deliberately *not* an MCP tool — a
      multi-minute blocking wait does not fit `kiln_batch`'s one-round-trip
      contract. Measured in use: 50.4 → 37.5 °C in 646 s.
      **Two harness defects found by asserting instead of observing.** The
      step test's profile carried a 1-minute dwell against a 900 °C/h ramp, so
      the run ended at ~105 s with PV at 38.6 °C and the remaining ~380 s of
      the sweep sampled a *cooling* jig — the trace read 0.38 °C/min, four
      times too slow, for a reason that is not the plant. And
      `sample_response()` indexed channels positionally in a list already
      filtered to valid ones, which would have relabelled every channel after
      a gap — the exact failure that turns a cross-zone measurement into
      fiction. Both fixed; every sample now carries `channels_c` for all
      zones.
      **Results.** Step response from an enforced cold start: PV
      37.51 → 44.37 °C over 487 s, executor `running` throughout, relay 1 and
      K4 closed, **driving-phase rise 1.82 °C/min**, arrival at t=135 s,
      worst post-arrival deviation 4.48 °C. Autotune: `state=done` at 450 s,
      **K = 31.36 °C/duty, τ = 184.7 s, L = 46.1 s**, SIMC
      `kp = 0.03196 / ki = 0.00017 / kd = 0.73614` — an independent second fit
      agreeing with the first (32.95 / 166.9 / 36.9) to within 5 % on K, which
      is the first time this board's plant model has been *reproduced* rather
      than merely measured. Gains still not accepted.
      **Zone interaction — the RGA's first run on real data.**
      `autotune_engine.h` said "no input cell has ever been filled on hardware
      ... this has never run on measured data"; it has now. Two cold-start
      autotune runs (zones 0 and 1, same power cycle — the matrix is RAM-only)
      filled `K = [[30.181, 5.519], [11.822, 23.266]]`, and the board computed
      `Λ = [[+1.1024, −0.1024], [−0.1024, +1.1024]]`, det 636.9. Every row and
      column sums to 1.0000 — Bristol's identity, which is what the test
      asserts, so it is a check on the implementation rather than on a number
      someone typed. **Verdict: the loops interact mildly and independent
      per-zone PID is legitimate on this jig.** Raw thermal coupling, measured
      alongside and **asymmetric**: firing zone 0 raises ch1 by 17.5 % and ch2
      by 8.7 % of its own rise; firing zone 1 raises ch0 by **43.5 %** and ch2
      by 17.7 %. Zone 1 leaks into zone 0 about 2.5× as hard as the reverse,
      which matters for any multi-zone schedule on this enclosure.
      **Superseded 2026-08-30 by a full 3x3 coupling matrix and RGA over all
      three zones, and again 2026-09-02 by a re-solved matrix** — current
      numbers live in `firmware/KilnFW/docs/PID_EXPANSION_PLAN.md` §2, not
      restated here.
      **Full multi-segment profile.** 42 °C dwell 6 → 52 °C dwell 6 → down-ramp
      to 46 °C, run end to end through `POST /api/profile_exec/start`: all
      three segments entered in order, all dwelled, peak 56.30 °C, K4 closed on
      **112/113 samples**, no heat commanded during the down-ramp (PV
      56.16 → 54.18 °C with relays open), ramp-lock never engaged, and every
      relay plus K4 released by the completion path rather than by teardown.
      *(NOT a test of multi-zone ramp-lock coordination — that needs two zones
      in closed-loop control, and zones 1/2 are `control_mode 0` here.)*
- [x] **Guard 1 aborted a healthy firing for settling.** Found by the profile
      run above, on its second dwell: zone 0 holding 50.7 °C against a 52.0 °C
      setpoint at full duty — the steady-state offset any finite-gain PID
      leaves — and `thermal_guard.c` tripped with *"heating but rose only
      −0.2C in 1min"*, aborting the whole firing. Guard 1 treated `error > 0`
      as "still climbing toward setpoint"; those are different questions, and
      once a loop arrives, high duty + positive error + not rising **is** the
      correct state. Every sufficiently long dwell on a sufficiently lossy
      zone would eventually abort. Fixed with an arrival band
      (`progress_band_c`, default 3 °C): outside it guard 1 is unchanged, so a
      dead element on a ramp — errors of tens of degrees — is still caught;
      inside it the zone must not *fall*, which is guard 2's rate test applied
      to a case that previously had no test at all. Five host tests, proven
      load-bearing by forcing the band to 0 (two fail, both pass at 3).
- [x] `pc_tools` moved to `tools/PcTools/`; GPIO probes built for both chips
      (ESP: deny-list incl. GPIO6; Pico: over SWD, GPIO6 read-only). **Pico
      probe bench-tested 2026-08-19, PASS.** ESP probe bench-tested 2026-08-19
      but blocked: the PC↔ESP command UART (COM9) is unresponsive independent
      of the M0 isolated link — see bench state below
- [x] Coordinated two-board test script (`tools/PcTools/scripts/
      coordinated_gpio_test.py`) — reaches each board by a path independent of
      the link under test; run 2026-08-19 confirmed the Pico half works and
      the ESP half hits the same COM9 fault above
- [x] OpenOCD wrapper covering both chips (program/reset/halt/read/write) —
      2026-08-17, `kilnctrl.debug_probe`
- [x] Per-processor console capture + interleaved log file
      (`kilnctrl-console-capture`) — host-verified only; the SAFETY log-relay wire path has since landed
      in firmware (`safety_link_service_log_relay()`, `safety_link_poll.c`,
      2026-09-20 per `tools/PcTools/TODO.md`)
- [x] **HW change: LCD backlight control — CLOSED 2026-09-04 (`be02d34`).**
      Flying wire (GPIO15 → module pin 8) is fitted, owner-confirmed by
      meter; `KILNCTL_BACKLIGHT_PWM_ENABLE` now defaults on and ON duty
      comes from the operator's brightness setting. Not yet confirmed by
      meter/eye that the panel actually dims — that's the next check, not a
      firmware gap. Full buildup history in `docs/COMPLETED_2026-09.md`.
- [x] **Second LCD panel (ST7796/MSP4031), auto-detection, display SPI
      async/DMA.** `firmware/KilnFW/docs/DISPLAY_ST7796_PLAN.md`, sequenced
      Phase 0 (bench facts/hazard measurement) through Phase 7 (UI). Phases 1
      (single-owner cleanup, bounded SPI-owner timeout — also closes
      `TODO.md`'s spi_owner unbounded-wait entry), 2 (panel codec extracted),
      3 (`panel_spi`/`st7796_panel` split, Kconfig-selectable) and 5 (FT6336U
      touch abstraction, unvalidated on hardware) landed 2026-09-01/02.
      Phase 4 (auto-detection) is done ahead of hardware: the detection logic
      is host-tested and wired into `panel_spi_blit.c` (`panel_spi.c`'s
      2026-09-04 split, see the 1500-line-rule item below), and is correctly inert
      today because both descriptors' `id_matches` stay NULL — the ILI9488's
      Sec.4 RDDID bytes were captured 2026-09-03 (`0x00 0x00 0x00`, MISO
      undriven, i.e. permanently unmatchable) and the ST7796's have never
      been read since the module has not touched J2. Phase 6 (SPI DMA) is
      also done ahead of hardware: 9.2/9.5/9.9 landed; 9.3 (PSRAM DMA), 9.4
      (hardware CS), 9.6 (async flush) and 9.7 (zero-copy flush) landed
      compiled-in but default-OFF behind their own Kconfig symbols; 9.1's
      instrumentation landed (`flush_last_us`/`flush_max_us`/`flush_count` on
      `GET /api/status`) though 9.1b's number is not yet recorded live; 9.8
      needed no code. **The owner connected the module to J2 on 2026-09-04 and
      it is now the panel in service** — the "has not yet touched J2" caveat
      above is superseded for everything except the STOP-block 5V I2C hazard
      measurement, which was never taken. Bring-up that day:
      `KILNCTL_DISPLAY_PANEL` was still pinned to ILI9488, so the board ran the
      wrong init table against real ST7796 silicon; and `main.c` only ever
      constructed an `NS2009Class`, so the fully written, host-tested FT6336U
      driver was never instantiated — a textbook consumer-without-producer.
      Both fixed (`16fe9ed`); touch answers at I2C 0x38. The real colour bug
      was neither inversion nor MADCTL: `panel_codec.c`/`panel_spi.c` sent
      LVGL's RGB565 little-endian where MIPI-DCS RAMWR wants MSB-first, and the
      code's own comment had the wire order backwards (`8174db5`). Every
      INVON/BGR experiment run before that fix was confounded and is not
      evidence. With byte order correct, MADCTL was re-measured and set to RGB
      `0x00` (`f493bf8`); **corrected to BGR `0x08` on 2026-09-23** after a
      strongly R/B-asymmetric colour sample showed the RGB setting was itself
      swapped (`st7796_panel.c`). INVON is deliberately absent (vendor
      transcription, guarded by `test_st7796_panel.c`). Touch axis mapping now
      lives on `touch_dev_t`, so panel and touch controller select
      independently (`KILNCTL_TOUCH_FT6336U`). ST7796 RDDID reads `0x00 0x00
      0x00` like the ILI9488 — MISO undriven — so `id_matches` stays NULL
      permanently on both and Phase 4 is inert by design, not by omission.
      **Moved to the owner table (display items, 2026-09-04 row):** a residual blue bias, with every firmware cause
      eliminated by measurement (camera response refuted by a neutral
      off-screen bezel sample; RGB565 field boundaries unit-tested against
      known values; LVGL double-swap ruled out; blit paths compiled out; SPI
      clock swept 20/15/10 MHz with the blue *fraction* flat at 0.62/0.61/0.58
      — `07cad60`, table in `DISPLAY_ST7796_PLAN.md` §4). Treat as a module
      characteristic needing the owner's eye, a colorimeter or a second unit,
      not more firmware. Touch corner accuracy CLOSED 2026-09-04 (`f028e2f`
      — Y was mirrored, `KILNCTL_TOUCH_CAP_INVERT_Y` now defaults on).
      The 5V I2C hazard measurement is likewise in the owner table. Rendering can now be
      checked without a person at the bench
      via `tools/PcTools/scripts/capture_lcd.ps1` (`5fd9761`) — sample pixels
      numerically, never by eye, and always include an off-screen reference.
      The only hardware change required remains a custom
      harness; the main board itself needs no modification
- [ ] **HW change: relay status LEDs** for K1–K4, S9
- [ ] **HW change: distinct connector types** for the thermocouple daughterboards
      vs. main-board connectors
- [ ] **HW change: I2C broken out on an expansion connector** (owner request,
      2026-08-28). For a future board revision, not the current one. Worth
      deciding alongside it: whether the expansion header carries power and at
      what rail, and whether the bus is the same one the SX1509 and the
      MCP23017 expanders sit on or a separate segment — an expansion connector
      that shares the relay expander's bus lets an add-on wedge relay control

**Bench state (2026-08-20):** ILI9488 LCD, ESP32-S3 JTAG, and Pico SWD all
verified working. Three MAX31856 ICs + thermocouples now fitted on the ESP32-S3
board (channels 0/1/2 reading correctly, `thermo_owner.c` unblocked); the
safety processor (RP2040) still has none fitted.

**Bench state (2026-08-24):** both UARTs work — the two blockers named above
are cleared. The isolated Pi↔ESP link is up and carrying telemetry at 9600
(M0; that figure was specific to the optocoupler pair fitted at the time and
does not describe the digital isolator that replaced it on 2026-08-25 — see
M0's note), and the PC↔ESP command UART on COM9 is responsive. Both firmwares were
flashed over JTAG/SWD today and verified running.

**Later the same day the safety processor's MAX31856 and thermocouple were
fitted** (this paragraph's earlier revision said "still not populated", which
was true when written and stopped being true a few hours later — the two
statements are hours apart, not a contradiction). Verified live:
`safety thermocouple valid | 30.20 C (CJ 28.08 C)`. It required a Pico reset,
because SPI init runs once at boot. The E-stop net measures low (a contact IS
fitted, contrary to `HARDWARE.md` §5's older note) and S7 is now genuinely
evaluated rather than masked by S5 — and correctly stays quiet, which is the
first real test of the `discrete_task.c` polarity fix (`642dd54`): with the
old inverted read this healthy board would now be latched on S7.

## M2 — `CommonFW`, before either firmware depends on it · *done, 2026-08-19*

Owned by [`firmware/CommonFW/README.md`](firmware/CommonFW/README.md). `kilnlink` builds
under both pico-sdk and ESP-IDF, both firmwares consume the same codecs for
every `LINK_PROTOCOL.md` sec 4/6 command, `pc_tools` cross-checks the same
byte vectors, and a CI grep (`tools/check_no_duplicate_crc.ps1`) keeps a
second CRC/framing implementation from reappearing outside `CommonFW`. Detail
in `firmware/CommonFW/README.md` and `firmware/CommonFW/docs/LINK_PROTOCOL.md`.

## M3 — Safety processor to first trustworthy reading

Owned by [`firmware/SaftyFW/TODO.md`](firmware/SaftyFW/TODO.md) phases 2–4. Independent of the
link, so it can run in parallel with M1 and M2 once M0 is out of the way.

- [x] FreeRTOS SMP skeleton, GPIO6 driven low first, watchdog with latched trip
      reason — all done 2026-08-16, build-verified
- [x] **The SAFETY processor's MAX31856 and thermocouple are now fitted**
      (2026-08-24, by the user). Verified on hardware the same day:
      `link up; safety thermocouple valid | 30.20 C (CJ 28.08 C)`, status
      flags `0x21` = `LINK_UP | TEMP_VALID`. This unblocked the real-reading
      work below it and immediately changed guard reachability — S5 (sensor
      invalid) stopped latching, which had been masking every later guard
      because `safety_guards_tick()` early-returns while any trip is latched.
      **Bring-up trap worth keeping:** the IC must be present BEFORE the Pico
      boots, since its SPI init runs once at startup. Fitted under power it
      reads `safety TC invalid` with nothing pointing at the real cause; a
      `debug_reset` over SWD is the fix.
      **And it exposed a decision that needs you** — see
      `firmware/SaftyFW/TODO.md`, "An uncommissioned safety processor grants
      heating enable": with the sensor real and the stale S5 latch cleared,
      the board granted heating enable while still reporting
      `commissioned: false`, i.e. with S1's absolute temperature ceiling
      disabled for want of `abs_max_temp_c`
      line above. Kept for one revision so anyone mid-task on the old wording
      sees why it changed.
      **Read the word "safety" carefully** — this item is about the RP2040's
      own thermocouple, not the main board's. `KilnFW`'s three channels ARE
      fitted and working: verified 2026-08-24 with all three reading ~35 °C,
      `SR 0x00`, and open-circuit detection confirmed genuinely enabled
      (`CR0 = 0x90`, so `OCFAULT[1:0] = 01`) — which is what makes "no fault"
      mean "a thermocouple is attached" rather than "detection is switched
      off". An absent TC on those channels would fault. The two sets of
      thermocouples are easy to conflate from this line alone, and doing so
      leads to "correcting" a true statement
- [x] MAX31856 driver + config plumbing (tc_type via flash-backed
      `config_store`, commissioned over `SAFETY_CMD_SET_CONFIG`) built and
      wired end-to-end in code (2026-08-19). ~~The part itself is not
      physically populated~~ — **fitted 2026-08-24 and reading correctly.**
      The LCD/web commissioning surface landed in M12 (CLOSED 2026-08-28). The
      four no-default section-1 fields are per-board commissioning values, not code; until set they keep
      `commissioned: false` and leaves S1's ceiling disabled
- [x] 13 of 13 guards (`SAFETY_MODEL.md` §4) implemented as pure functions and
      host-tested against synthetic inputs. **S8 (rate-of-rise), the last
      holdout, gained its pure-module implementation and integration on
      2026-09-03** (`safety_guards.c`'s S8 block, `safety_core_load_guard_cfg()`
      wiring gated on `CONFIG_STORE_SET_MAX_RATE_C_PER_MIN`, `test_s8()` +
      `test_safety_core_s8_wiring.c`, `SaftyFW/docs/GUARD_TEST_MATRIX.md`).
      It ships deliberately off — `max_rate_c_per_min` defaults to 0.0f,
      the same "no default by design" shape S1 uses for `abs_max_temp_c` —
      so **commissioning `max_rate_c_per_min` is now what enables it**,
      superseding the earlier finding here that the field would enable
      nothing. **Input wiring now complete (2026-08-24):**
      `safety_core_build_input()` populates every field the guards read —
      `context_valid`, `any_current_present`, `relay_commanded_recently`/
      `_continuously`, `zone_count`, the setpoint/measured reductions,
      `sample_counter_advancing`, both discretes and `reboot_grace_active`.
      The older "only S5/S6b/S7/S12 are reachable, the other 8 have no
      producer" finding is superseded: what still holds a guard dormant is a
      missing **commissioning value** (S1's `abs_max_temp_c` defaults to 0 =
      never trip; S13 needs `tc_source`/`borrowed_zone_index`), which is a
      different kind of gap from a missing producer. Two real producer bugs
      were found and fixed on 2026-08-24 — the E-stop polarity was inverted
      (S7 could not fire) and `current_sense_set_cal()` was never called, so
      `any_current_present` was permanently false (S3/S9/S11 and S6b's
      current-gated trip could not fire). ~~The reachability count in
      `GUARD_TEST_MATRIX.md` predates both fixes; re-establish it rather than
      trusting the old number.~~ **Re-established 2026-09-03**
      (`GUARD_TEST_MATRIX.md` §6c): old count was 6 of 13 structurally
      reachable (computed before either fix and before S8 existed); S8
      itself gained its implementation and integration on 2026-09-03 and is
      now the same class as S1/S13 — implemented and integrated but
      deliberately configured off pending commissioning, not unreachable.
      See `SaftyFW/docs/GUARD_TEST_MATRIX.md` for the current reachable-count
      recomputation (S14 is new since 2026-08-28 and tracked separately). S3,
      S6a, S7, S9 and S11 moved from blocked to reachable — S6a's own
      `main_fault_asserted` wiring is a third fix in the same window, beyond
      the two named above. S1, S13 and S14 remain deliberately blocked by
      commissioning gaps, not producer bugs — §6c distinguishes that from an
      unreachable guard explicitly. One stale claim inside the matrix itself
      was also caught and corrected in the same pass: S13's row said
      `sample_counter_advancing` had no producer at all; it does now
      (`safety_core.c:957-960`), and `tc_source` alone is what still blocks
      S13. Host suite re-run in the same pass: 1983/1983 checks pass (the
      matrix's old "452/452" checklist line was itself stale, from before
      the suite grew ~4.4x).
- [x] CI grep: `safety_core.c` never includes the link header — 2026-08-16,
      `firmware/SaftyFW/tools/check_isolation.ps1`

## M4 — Relay authority

Owned by [`firmware/SaftyFW/TODO.md`](firmware/SaftyFW/TODO.md) phase 5. First milestone that can
physically stop a kiln, and the first that can nuisance-trip one.

- [x] Relay owner task is the sole writer of GPIO6 — confirmed by whole-tree grep
- [x] Trip latches and requires an explicit `CLEAR_TRIP` to clear, refused if
      the tripping condition re-fires on a one-tick retest
      (`safety_guards_try_clear()`); wired end to end PC→ESP→Pico and
      ESP-side send (`safety_link_send_clear_trip()`) plus web/UART surfaces —
      all built and host-tested (2026-08-19). **Known scope limit** (documented,
      not a bug): a graduated/windowed guard's elapsed-time accumulator resets
      on clear, so it re-trips on its own timescale rather than instantly.
      **Hardware-verified 2026-08-23/24**: the physical link has carried real
      CLEAR_TRIP frames. Refused correctly against a latched S5 with the
      safety thermocouple genuinely absent, accepted once the tripping
      condition cleared, and the board never rebooted in either case — which
      it originally did, via a `log_task` stack overflow on the refusal path
- [x] **K4 now has a real energize path.** The "zero callers" finding of
      2026-08-20 is stale: `safety_core_request_enable()` calls
      `relay_owner_command_energize()` (`safety_core.c`), reached from
      `link_task`'s enable handler, and it refuses ON when the safety
      thermocouple is declared absent or a trip is latched.
      **Enable is now GRANTED on real hardware (2026-08-24)** — the
      thermocouple is fitted, the stale S5 latch cleared, and the board
      reports `heating enable granted`. ~~The bench cannot demonstrate a
      genuine heat-enable until the safety thermocouple is populated~~ — that
      blocker is gone.
      **Observed closing, 2026-08-29.** Not with a meter and not with an LED
      — with the element. Until this date nothing in the normal firing path
      ever sent `SAFETY_CMD_REQUEST_ENABLE` at all: `profile_executor.c` and
      `autotune_engine.c` had *zero* calls to `safety_link_request_enable()`,
      so every firing and every autotune this firmware ever ran closed K1 and
      left K4 open. That is what "40 minutes of commanded heat moved this jig
      0.67 C" was actually measuring. With `heat_enable.c` wired in, the same
      jig on the same profile went 32.1 → 47.5 C, `safety_relay_energized`
      true on every poll of the run and false again the moment it stopped.
      A contact that passes enough current to move a thermocouple 15 C is
      closed. What is still unobserved is the *mechanical* state under a
      fault — a welded contact reading closed while the request is released
      — which is M1's LEDs, not this.
      And note what granting it exposed —
      `SaftyFW/TODO.md`'s "An uncommissioned safety processor grants heating
      enable": permission is given while S1's absolute ceiling is disabled for
      want of `abs_max_temp_c`
- [x] Rule engine drives relays through the existing owner arbitration —
      `rules_task.c` claims `RELAY_OWNER_RULE` and never writes the SX1509
      directly, so precedence is PROFILE/AUTOTUNE > RULE > MANUAL. Fails safe
      on safety fault, down link, OTA in progress, and on its own stale-tick
      watchdog. **Rules may never command a zone-assigned (PID/thermocouple)
      relay** — owner's scope rule, enforced in the evaluator, the task and
      the POST handler; heater relays stay readable as rule conditions.
      2026-08-22, verified on hardware before the bench was disassembled.
      **The rules engine was deleted on 2026-08-28 (M11)** — this bullet is
      kept because the arbitration it describes is still live and is what
      firing-profile relay/IO segments now claim through. The owner's scope
      rule survived the deletion intact: a segment may not command a
      zone-assigned relay either
- [x] Dashboard/readiness no longer report the safety link as up merely
      because the driver object exists — both call sites now consult the real
      staleness-gated `link_up`. This was a live false positive: the board
      reported "safety=up" with the UART unplugged. 2026-08-22
- [ ] S9 trip-ineffective escalation proven with a deliberately welded contactor
      (hardware-gated). **Not a SimFW task, checked 2026-09-03**: SimFW is gone
      (removed `8553244`); even the tool it was checked against for this exact
      question required "physically driv[ing] current into the CT," per that
      removal commit's own audit. S9's latch needs the CT's real analog
      current signal (see the M4 table row above for the code path), which
      only a hardware jig can supply, plus a CT fitted and commissioned
- [ ] Every guard exercised per
      [`GUARD_TEST_MATRIX.md`](firmware/SaftyFW/docs/GUARD_TEST_MATRIX.md) —
      §2's host-provocation table is fully audited (452+/452+ checks pass);
      §3's hardware-trip rows remain open (no bench hardware attached)

## M5 — The link carrying real traffic

Owned by [`firmware/SaftyFW/TODO.md`](firmware/SaftyFW/TODO.md) phases 6–8, contract in
[`firmware/CommonFW/docs/LINK_PROTOCOL.md`](firmware/CommonFW/docs/LINK_PROTOCOL.md).

- [~] Current sensing: load-active detection and a power estimate (not an
      over/under-current trip) built and wired onto `SAFETY_CMD_POWER`.
      **2026-08-24: the calibration was never actually loaded** —
      `current_sense_set_cal()` had no caller anywhere, so `amps[]` was
      permanently 0 and `any_current_present` permanently false, silently
      disabling S3/S9/S11 and S6b's current-gated trip while S4 warned
      forever. Now loaded at boot and on every `COMMIT_CONFIG`, and presence
      detection is decoupled from `k_ct_v_per_a` (deciding whether current
      flows never needed a volts-per-amp scale). `CURRENT_SENSE.md` §5 and
      `CONFIG_REFERENCE.md` both claimed a wrong `k_ct_v_per_a` could not
      affect guard behaviour; that was false and is corrected. `context_valid`
      is also computed now — see M3's guard bullet. **Still open**: the
      per-channel CT-to-jack commissioning check on real hardware. The ADC noise
      floor is measured (2026-09-06 and 2026-09-18 captures,
      `firmware/SaftyFW/docs/CURRENT_SENSE.md` section 4: 3 sigma about 13 counts
      on the fitted channel, std 3.8-4.7 counts), below the uncommissioned
      presence fallback margin of 25 counts
- [x] ESP → Pico context frames (`SAFETY_CMD_PUSH_CONTEXT`, incl.
      `relay_recent_mask`) built from live board state — 2026-08-18.
      **Hardware-verified 2026-08-24**: the Pico is on the bench, the link is
      up, and `context_valid` is computed from frames that actually arrive.
      The "no Pico on this bench" caveat this bullet used to carry is retired
- [x] Pico → ESP telemetry (status, diagnostics, firmware version, trip events,
      power) — all five frame types have working codecs, send paths, and
      `KilnFW`-side decode/dispatch, plus PC-facing `GET_DIAG`/`GET_TRIP_EVENT`
      subcommands (2026-08-18–19). **Now hardware-verified (2026-08-23/24)**:
      M0 is cleared, status/diag/power frames cross the real wire, and the
      diag/power applied counters were observed climbing at the expected
      0.5/s over a 90 s soak. Getting there needed a UART TX self-start fix —
      an edge-triggered TX interrupt that never re-armed stranded a frame in
      the ring silently, with no counter tripped
- [x] Pico never blocks on the link — all five no-wait rules audited clean
      2026-08-18 (no ACK/retry, bounded non-blocking TX, `safety_core.c` never
      calls into the link, correct task priority/core affinity)
- [x] Mutual version handshake: `ANNOUNCE_VERSION` both ways, `min_compatible`
      checked in both directions, both firmwares on the shared codec
- [x] TX ring reserves capacity for telemetry; log frames dropped above a 50%
      watermark and the drops counted
- [x] Borrowed-thermocouple staleness split correctly across S11/S13/S6 —
      audit-confirmed 2026-08-18, no code fix needed
- [x] `SAFETY_CMD_COMMIT_CONFIG_REJECTED` (0x20) — a refused commissioning
      commit used to be indistinguishable from an accepted one. The Pico now
      names the offending `param_id` and a reason code (RANGE /
      CONTRADICTION), and `safety_cfg_http.c` surfaces it in the page's error
      text instead of "sent, awaiting confirmation". 2026-08-22, host-tested
      both ends; not hardware-verified (M0)
- [x] `SET_LOG_LEVEL` (0x1B) reachable from the ESP — the codec and the Pico
      consumer existed with no caller, so the feature was dead. Now
      `POST /api/safety/log_level`, deliberately API-only (a bench knob, not
      an operator control). 2026-08-22
- [x] LCD stopped showing a raw `reason 0x%02X` where the web showed decoded
      words — the two same-language copies are one shared table
      (`safety_trip_words.h`). 2026-08-22

## M6 — Throw the liveness switch

The point at which the two processors become one system. Deliberately separate,
because it changes what a bare main board will do.

- [x] Link staleness → fault at a fixed 1.5 s ceiling, 30 s silence aborts a
      running firing, boot-time `FW_VERSION` request retried until answered,
      and a documented bench escape hatch (`safety_link_fault_on_link_loss`) —
      all built 2026-08-18/19. Code-verified and flashed. **The Pico is now on
      the bench (2026-08-24) so the "no Pico" caveat is gone, but the TIMING
      half is still unverified**: nobody has held the link down with a
      stopwatch to confirm the 1.5 s ceiling and the 30 s firing abort fire
      when they should. That is a bench procedure, not a code gap
- [x] GUI (web + LCD) surfaces safety temperature, enclosure temperature, and
      power — built and wired to the same status cache the wire frames land
      in. Frames arrive every 500 ms. The safety MAX31856 was fitted
      2026-08-24 and reads live (M3), so safety temperature is a real value; the
      current channels report the CT hardware actually fitted (one summed CT
      on channel 2 since 2026-09-05) and read 0.00 A where none is, which is
      honest reporting of absent hardware, not a code gap
- [x] **AP-fallback end to end, PASSED 2026-09-29** (`docs/BENCH_TEST_LOG.md`
      Test B): home network made unreachable (forget + forced mode-cycle —
      `wifi_forget` on the associated SSID does not itself force a
      disconnect), the board's own SoftAP came back up, home was restored via
      `wifi_add_network`, and the board rejoined with the saved-network list
      matching baseline. Still open: a router with deliberately-wrong static
      config was not part of this run — that specific scenario is untested;
      see `KilnFW/TODO.md` Wi-Fi

**2026-08-20: a large batch of UI, Wi-Fi, and boot-stability bugs were found
and fixed during a full hardware test pass** — profile/readiness reporting,
the LCD no-scroll rewrite, captive-portal DNS hijack, gzip content
negotiation, the Digital Fire built-in schedules, a thermocouple-fault page,
web DHCP/static-IP toggle, and others. Full list, and the ongoing ledger, is
in `firmware/KilnFW/TODO.md` and `firmware/KilnFW/docs/UI_PLAN.md`; two hazards worth reuse
were promoted to the decisions table below (internal-SRAM exhaustion at task
creation, and the UART owner's per-transfer heap churn).

## M7 — Repo reorganisation · CLOSED 2026-09-05

Owned by [`docs/REPO_LAYOUT.md`](docs/REPO_LAYOUT.md). All items done,
including `hardware/UnitTestFixture` (owner decision: KEEP, 2026-09-05). Full
detail: [`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#m7--repo-reorganisation-closed-2026-09-05).

## M8 — Field updates

Owned by [`firmware/CommonFW/docs/UPDATE_PROTOCOL.md`](firmware/CommonFW/docs/UPDATE_PROTOCOL.md)
and [`firmware/SaftyFW/docs/BOOTLOADER.md`](firmware/SaftyFW/docs/BOOTLOADER.md);
tracked as `KilnFW/TODO.md` section 9 and `SaftyFW/TODO.md` phase 10.

Last, and genuinely last: a bootloader is new code in the component with nothing
behind it, and it is only defensible because SWD sits underneath as the recovery
path. Two facts set the shape of this milestone:

- **The RP2040 mask ROM has no UART bootloader.** Updating the Pico over the
  isolated link means writing one. It is written once over SWD and never
  updates itself.
- **You cannot OTA your way into being OTA-capable.** The ESP needs a new
  partition table with two app slots, and a partition table can only be written
  over a cable.

- [x] **Measure the isolated link's real error rate — done, and 115200 did
      not work at all under the old optocoupler pair.** The optocoupler pair
      capped the link at 9600 (see M0); that pair was replaced by a digital
      isolator (U6) on 2026-08-25 and the ceiling no longer applies, so the
      committed baud is being re-measured (`KILNCTL_SAFETY_BAUD_RATE` in
      `KilnFW/App/drivers/Kconfig`). The update transfer's error rate at
      whatever the current baud is, over a sustained multi-megabyte run, is
      still unmeasured. Retry cost is still 200 ms × up to 10
- [x] Real flash size established (N16R8, 16 MB/8 MB PSRAM) and declared in
      `sdkconfig` — 2026-08-17. **Both follow-ups are now done**: the
      two-app-slot table exists (`otadata`/`ota_0`/`ota_1`/`factory`/
      `pico_img`/`coredump`, and `factory` moved to 0x810000 on 2026-08-21),
      and the bootloader + partition table were flashed and verified on the
      physical board over JTAG on 2026-08-24. **Superseded 2026-09-17:** the
      single-slot table (`docs/OTA_SINGLE_SLOT.md`) replaced `ota_0`/`ota_1`/
      `factory` with one `app` slot plus a `recovery` image, and `flash_firmware()`
      now writes `app`, so a bench-flashed build exercises the rollback/boot-confirm
      machinery
- [x] `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, app confirms itself only after
      NVS + safety link + web server are up — host-build-verified, not yet
      hardware-flashed
- [~] Pico flash layout/metadata frozen (reserved `signature[64]`, `sig_required`,
      pubkey region) and implemented in `metadata.c`/`flash_layout.h` — design
      and code done 2026-08-19; not flashed or hardware-verified (no RP2040
      attached)
- [~] Pico bootloader: GPIO6 low first, per-boot CRC, `boot_attempts` fallback,
      and a real recovery-mode UART1 receiver (not beacon-only) — all built
      and host-build-verified 2026-08-19; not flashed or exercised over a live
      UART1 link
- [x] Mutual protocol-version check landing with M5 — both firmwares on the
      shared `kilnlink_announce` codec, GUI shows both sides' versions and
      names which is older. Not verified against real mismatched hardware
- [~] Compatibility floor (frame ids `0x00`–`0x0F` reserved, never gated on
      `peer_version_compatible`) — frozen and implemented; not verified
      end-to-end against a live mismatch
- [x] Image header validated before the first erase (2026-08-17)
      -- ESP side now host-tested (2026-10-04): `ota_esp_image_header_check()`,
      `test_ota_esp_image_header.c`
- [x] Challenge–response on the AP password, never crosses the wire, 3-failure
      lockout (2026-08-17)
- [x] Both update paths refused unless idle and cool, with the specific
      blocker named (2026-08-17)
- [ ] Link-loss heating block **not** bypassed during a Pico update —
      pinned in CI on both sides (2026-09-04), still OPEN as a
      hardware-exercise item (a test suite is not a substitute for running a
      real update on a real board; hardware-gated):
      - KilnFW side: `firmware/KilnFW/App/test/test_safety_link_compile.c`
        now links the REAL `relay_authority_on_blocked()` (App/drivers/
        relay_authority.c — previously stubbed everywhere else in the host
        suite) against a real `SafetyLinkClass`, and proves
        `safety_link_set_update_in_progress()` (the call `ota_pico_relay.c`'s
        relay task makes around a Pico relay) does not relax an asserted
        `SAFETY_FAULT_SRC_SAFETY_LINK` fault, and that a link going stale
        mid-update still denies heat. Negative-tested: temporarily made
        `safety_link_set_update_in_progress(true)` clear `fault_sources`,
        confirmed 4 checks fail by name, reverted.
      - SaftyFW side: `firmware/SaftyFW/test/test_update_task_relay_wiring.c`
        source-scans the real, non-host-compilable `update_task.c` (same
        precedent as `test_safety_core_s8_wiring.c`/
        `test_safety_core_polarity_wiring.c`) and fails closed if it cannot
        locate either file or `relay_owner_command_energize()`'s real
        signature; pins that `update_task.c` calls no relay_owner_* mutator
        and touches no relay GPIO. Negative-tested: added a call to
        `relay_owner_command_energize()` into `update_task.c`, confirmed the
        scan fails by name, reverted.
      - Still needed: an actual Pico OTA exercised on real hardware with the
        link deliberately dropped mid-update, confirming no relay ever
        energizes and the fault stays latched after the update ends.
        **Blocked, 2026-09-18, by the two serially-blocking defects in the
        next items — not by prerequisite P1, which is closed.** The test design
        is settled
        (drop the link by halting the ESP mid-relay and hold past the 120 s
        `link_dead_hard_s` backstop — `firmware/SaftyFW/src/config_store.c:900`
        — so `SAFETY_TRIP_LINK_DEAD` latches, polling the relays throughout)
        and the slot image is built. The only missing thing is that the
        update cannot reach the data phase at all.
      - **2026-09-21 SKIP note:** hardware-exercise attempt checked the premise first -- the bench Pico runs a flat image (two-slot bootloader install is owner-gated NO-GO per `docs/PICO_AUTO_UPDATE_PLAN.md` section A), and the board's own `ota_status()` history shows the last Pico relay attempt already refused structurally (`REFUSED_RUNNING_IMAGE_OVERLAP`) before reaching the data phase, so no update -- and therefore no link-loss window -- can be pushed on this fixture today. No board state changed. Full record: `docs/COMMISSIONING_TEST_MATRIX.md` "Link-loss heating block during a Pico update -- 2026-09-21 hardware exercise (SKIP)".
- [x] **An ESP-driven Pico OTA cannot reach the data phase — observed on real
      hardware 2026-09-18, FIXED the same day by `e59b0328`; only the hardware
      exercise remains.** The fix erases the Pico's destination slot in 4K
      sectors instead of 64K blocks (`UPDATE_TASK_ERASE_CHUNK_SIZE`, pinned to
      `HAL_FLASH_ERASE_SIZE`, the smallest unit the HAL can express) and feeds
      the hardware watchdog between sectors through one shared owning
      function, `watchdog_task_feed_if_all_within_deadline()`, which
      `watchdog_task_fn()` now calls too rather than carrying its own copy of
      the gate-then-feed sequence. The feed policy is unchanged — it happens
      only if every registered task is within its own deadline, so a wedged
      safety processor still starves the watchdog and still reboots, including
      mid-update. **2026-11-29 update: the 4K-sector fix was not the whole story. The bench showed the Pico resetting with boot reason 0x12 (WATCHDOG | MALLOC_FAILED): pico-sdk `flash_safe_execute()` creates and deletes a lockout task per call (~1.2 KB heap each, freed only by idle cleanup), exhausting the 56 KB heap after about 9 sector erases. Fixed in code by `SaftyFW/src/flash_lockout.c` (persistent static per-core lockout tasks); not yet verified on hardware.** **Still needed: a real ESP-driven Pico OTA on hardware,
      reaching and completing the data phase.** The original observation, kept
      because it is the evidence the fix is graded against: the ESP staged the
      image and started the
      relay; the RP2040 then hardware-watchdog-reset partway through erasing
      the destination slot, so it never confirmed `RECEIVING`, and the ESP
      failed the relay at its 15000 ms erase timeout with `Pico did not
      confirm RECEIVING within 15000 ms of erase` (`RELAY_ERASE_TIMEOUT_MS`,
      `firmware/KilnFW/App/drivers/net/ota_pico_relay.c:111`; the message is
      formatted at `:448`). Evidence: `safety_get_diag()` immediately
      afterwards reported `boot reason: watchdog | state grace | uptime
      24007 ms`, against an uptime of 2552017 ms and state `armed` moments
      before. **The failure was safe** — relays R1-R4 read 0 throughout, no
      trip latched, the configuration survived (`config_version` 162,
      `config_crc` 53177, both unchanged) and the board returned to `armed`
      on its own — but the ESP-driven Pico update path is non-functional on
      this hardware today. Observed facts only, no root cause asserted here;
      the diagnosis lives in
      `docs/audits/pico_ota_erase_watchdog_reset_2026-09-18.md`
- [x] **A second, independent defect blocked the same path: the ESP staged the
      Pico image with the wrong CRC-32 parameterization — 2026-09-18, FIXED
      the same day by `fabd270f`; only the hardware exercise remains.** The
      arithmetic moved into its own module,
      `App/drivers/http/ota_image_crc.c`, specifically so it could be pinned
      by a known-answer test (`test_ota_image_crc.c`) — HTTP handlers in this
      project are target-build-only and do not link into the host suite, so a
      test written against `ota_pico_do_stage()` would never have run. Both
      ends of the comparison are now pinned to one value: SaftyFW's half has
      been held to the standard CRC-32 check value by
      `test_bootloader_metadata.c` the whole time. Reproduced numerically
      before the fix over a real 114796-byte image — the firmware's
      parameterization yielded `0xBA38A716`, exactly what the board reported
      when staging, against `0x83C472EF` for true CRC-32/zlib; the file was
      never wrong. **Still needed: an ESP-driven Pico update on hardware
      passing the verify step it could never previously pass.** The original
      diagnosis, kept as the evidence the fix is graded against:
      `ota_http_pico.c` seeded the accumulator with `0xFFFFFFFF` and applied a
      final XOR on top of `esp_rom_crc32_le()`, which already performs both
      inversions internally, so the ESP sent a different CRC-32 variant of
      the same, correct bytes and the Pico's verify step could never agree. It
      failed closed — a corrupt image could not reach the active slot — but every
      ESP-driven Pico update ended in `ERR_CRC_MISMATCH` regardless of link
      quality. **The two defects were serial, not alternative: fixing the
      erase/watchdog failure alone only advanced the failure to the CRC check
      rather than producing a working update — which is why both fixes are
      prerequisites of the one remaining hardware exercise.** Diagnosis:
      `docs/audits/pico_ota_staged_crc_mismatch_2026-09-18.md`. This also
      identifies the cause behind `firmware/SaftyFW/TODO.md` Phase 10's open
      "reconcile host-side vs ESP-side UPDATE_BEGIN image CRC" item, which
      recorded the symptom in September
- [x] MCP tools for OTA (ESP update, Pico update, status; the challenge tool was
      deleted with the AP-password HMAC 2026-09-29),
      plus explicit ESP and Pico rollback and a web `/ota` page — built and
      unit-tested against mocked HTTP (2026-08-18–19); not yet exercised
      against a physical board
- [x] `SAFETY_CMD_ANNOUNCE_REBOOT` sent before a routine ESP reboot so a
      firmware update doesn't trip S6(b) — 20 s grace window, host-tested;
      not hardware-verified (no board attached to confirm a real reboot
      suppresses the trip)

## M11 — The UI the owner actually asked for · *opened and CLOSED 2026-08-28*

Owned by [`firmware/KilnFW/TODO.md`](firmware/KilnFW/TODO.md) and
[`firmware/KilnFW/docs/UI_PLAN.md`](firmware/KilnFW/docs/UI_PLAN.md). **CLOSED
— all items landed and are hardware/migration-verified.** A batch of direct
owner requests that changed persisted data structures and deleted the rules
engine subsystem: relay control consolidated into the diagnostics Danger
Zone; board-health/thermocouple-fault pages folded into `/diagnostics`;
safety pages grouped into one nav group; shared per-zone timing profiles
(`ZONES_CFG_VERSION` 8→9); relay/IO segments added to firing profiles
(`PROFILE_VERSION` 2→3); the rules engine deleted in favor of segments; LCD
pages consolidated the same way, plus a planned-profile preview. Full
detail, including the durable `zones_cfg_t`/`profile_t` migration-hazard
note (persisted structs that embed arrays by value displace every element
after an insertion — read this before touching either struct again):
[`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#m11--ui-consolidation-full-detail-moved-2026-09-04).

## M12a — The commissioning surface lied · *opened and closed 2026-08-28*

**CLOSED.** An opus audit found the safety commissioning page reported
`{"ok":true}` on writes the Pico had actually rejected (four independent
defects: an ACK that couldn't fail, a rejection race that got dropped, a
stale NVS cache presented as current, and an unconditional `"set": true`).
All fixed and hardware-verified the same day (`ddbd024`, `3149393`);
`abs_max_temp_c = 80` is committed and confirmed on the bench, and fixing it
exposed a second defect (config page 1 always timing out — the ESP had never
once fetched a config page in the project's history), also fixed the same
day. The write-window constraint this uncovered (config writes refused
outside the ~60s boot GRACE period) shaped M12's design below. Full
postmortem: [`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#m12a--the-commissioning-surface-lied-full-postmortem--opened-and-closed-2026-08-28).

## M12 — Commissioning the operator can actually do · *opened and CLOSED 2026-08-28*

**CLOSED.** All items landed and are hardware/code-verified, including the
2026-08-28 same-conversation additions and the 2026-09-15 S14/S15 correction
(`b5cb83a4`, `c0729e1e`). Every row in this milestone was already ticked by
2026-09-15 — found stale-presented-as-live during the 2026-09-16
roadmap-upkeep sweep and collapsed here. Full detail:
[`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#m12--commissioning-the-operator-can-actually-do-full-detail-moved-2026-09-16).

## M13 — Every fault says what was detected, and what to do · *opened 2026-08-28*

A standing requirement from the repo owner, not a one-off fix: **"all faults
reported to the user should come with instructions on how to fix them or more
importantly what was detected wrong."** Note which half he called more
important — the cause, not the remedy. Treat this as a rule that applies to
every fault surface added from here on, not a milestone that closes.

It came from S6a, which is the worst case and therefore the right example. S6a
is `mainFault` (GPIO10) LOW, debounced 200 ms. The safety processor sees ONE
BIT and cannot know why — that independence is deliberate and is not to be
traded away. But the ESP does know: `fault_sources` is a bitmask of MANUAL /
PC_LINK / THERMO / SAFETY_LINK / APP / THERMAL_SANITY (`safety_link.h:139-142`),
and `dashboard_http.c:261` already reads it. So the cause was measured, held,
and simply never shown next to the trip.

**Landed 2026-08-28, all of it — S6a's fault-source decode (shared
`safety_trip_words.h` table across web/diagnostics/LCD, captured AT TRIP
TIME not read live), real numbers on every `safety_trip_t` cause line,
KilnFW-side fault coverage, and an explicit non-clearable notice for S9.**
Full postmortem: [`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#m13m14--fault-reporting-and-verification-findings-full-detail-moved-2026-09-04).

**Second sweep, 2026-09-16** (following `6985c89b`'s zones-config
migration-persist fix, which explicitly did not review the rest): widened the
hunt for give-up paths whose only output is `ESP_LOGE` with no web/LCD/API
surface. Found and fixed two gaps, both in `kiln_cfg_swap.c`'s
`kiln_cfg_swap_boot_recover()` (the two-processor config-swap boot-recovery
state machine) — its seven failing branches (unreadable/CRC-bad pending
record, no safety link for PICO_OPEN/PICO_DONE, rollback-failed,
ESP_DONE re-read-failed with fallback-rollback-failed, ESP_DONE
esp/pico-mismatch, unrecognised marker) only ever logged and left heaters
alarmed with no operator-visible cause or remedy. Added
`kiln_cfg_swap_boot_fault_t`/`kiln_cfg_swap_get_boot_fault()` (same
first-one-latched-wins convention as `zones_cfg_load_fault_t`), wired through
`dashboard_http.c` -> `dashboard_status_http.c`'s `/api/status` JSON ->
`main_page.html`'s new banner -> `ui_page_home_refresh.c`'s LCD trip strip.
Also found, while wiring this, that `6985c89b`'s own
`zones_config_migration_persist_fault` fields were populated in
`dashboard_http.c` and consumed by `main_page.html`'s JS but were **never
serialized** into the `/api/status` JSON in `dashboard_status_http.c` — that
banner was dead code since it landed; fixed in the same pass. Host tests:
two new cases in `test_kiln_cfg_swap.c` (fault latches with an actionable
reason; first-one-wins across two different failures), both negative-tested
by hand against the production latch guard. Other candidate surfaces
reviewed and judged already adequate or out of scope this pass:
`estop_verification_clear()`/`safety_cfg_write.c` (already returns an
actionable reason to the HTTP caller), `ota_pico_relay.c`'s retransmission
give-up (already surfaced via OTA status), `safety_cfg_store_flush_if_dirty()`
(self-heals on next refetch), and `thermo_task.c`'s SWD-only
`s_reconfig_gave_up` counter, ~~not conclusively checked against the generic
TC-invalid path this pass — left open for a future sweep~~. **Closed the same
day, `9d600ac8`: `thermo_task_reconfig_gave_up()` is now wired into
`kilnlink_diag_t` bit4 (`link_task.c`) and surfaced on the ESP side as
`safety_tc_reconfig_gave_up` through `dashboard_http.c` ->
`dashboard_status_http.c`'s `/api/status` JSON -> `main_page.html`'s banner.**
This remains a
standing rule, not a milestone that closes.

**Third sweep, landed 2026-10-03 (`db2bd5d9`, `73debf63`) and flashed to the bench
2026-10-04:** a per-boot startup-fault latch,
`firmware/KilnFW/App/drivers/common/startup_faults.{h,c}`, with
`startup_fault_note()` placed on 13 boot-path failure branches that previously
only logged (`main_boot_early.c`, `main_bridges_bringup.c`,
`main_control_bringup.c`, `main_network_http.c`, `profile_executor_start.c`),
surfaced as a new advisory `startup` item in `GET /api/readiness` naming each
latched fault and its impact. RAM-only, no NVS, no new task or route. The bench
board reads `ok startup: every required task and subsystem started this boot`.

**Fourth sweep, landed 2026-10-04 (`8ebed650`, `a548dfc6`) and flashed to the bench the same day (`7e31cafd` content, `startup` item ok, 25 ids armed):**
twelve more ids (13 to 25): boot_guard mutex/NVS/persist failures, the
danger_mode task, the nine PC-link bridge tasks and the flash worker,
dns_hijack socket/bind/task, the 23 `*_http_start` failures under one
`HTTP_ROUTES` id (the per-group log line still names the group), the web-auth
route groups, the six settings stores (`unit_pref`, `ramp_assist_cfg`,
`profiles_builtin`, `profiles_favorites`, `kiln_cfg_store`,
`safety_cfg_store`), `pico_auto_update` (inside the non-recovery branch),
the heartbeat monitor, time sync, touch (noted only when the controller
answered the probe and then failed, never when absent) and the screen-idle
and backlight tasks. The review found three notes that could never fire
because the start functions always returned `ESP_OK`; `a548dfc6` makes
`time_sync_start()`, `unit_pref_start()` and `ramp_assist_cfg_start()` return
the real error on partition-init or unrecovered open/read failure (callers
only log and note, stored defaults unchanged); `9e5b8005` adds host tests for
those returns (partition-init failure, scripted open error, corrupted read,
and the cfg_fs file fallback still returning `ESP_OK` with the file value;
sntp init failure propagated, TZ still applied), negative-tested at
`test_unit_pref.c:328`. `time_sync_start()` still swallows a partition-init
failure, acceptable because `unit_pref_start()` opens the same partition
later in the same boot and notes it. The impact strings are held to
100 characters by the host test so the readiness `detail[192]` budget holds
(17 + 63 + 4 + 99 + NUL = 184). Skipped as debug-only or cosmetic: the log,
touch, ui_test and gpio_probe bridges, `board_temps_start`, `mdns_init`;
skipped as already surfaced: i2c/SX1509/kiln_io/spi/thermo bring-up,
`safety_link_start`, the UART owner/protocol init. Row 19 audited 2026-10-04
(`aaed0689`): every boot-path persist write outside the settings stores is
either self-retrying with no data loss (legacy partition migrations, kiln_cfg
v1/v2 to v3 rewrites, the iter_tune NVS catch-up), a cfg_fs file sync where
NVS stays authoritative and only the file goes stale, or already surfaced
(zones migration write-back, kiln_cfg_swap boot recover, boot_guard, cfg_fs
mount/format); no new note. `eb4090f5` makes `FT6336U_start()` return
`ESP_ERR_INVALID_RESPONSE` for an identity mismatch or a failed ID read, so
that case now notes STARTUP_FAULT_TOUCH; an absent panel stays
`ESP_ERR_NOT_FOUND` and un-noted (the bench panel passes the identity check,
so no standing fault). Found by that audit's review, open: `relay_cycles.c`
`migrate_from_default_partition()` runs on every boot (`relay_cycles_init()`
never checks whether the kiln partition already holds `NVS_KEY_CYCLES`,
contrary to its own comment), so a board that predates the partition split
and still carries the old default-partition copy would have its live wear
counts and relay types overwritten by the stale v1 copy each boot; fixed in
`0c39f72f` (migrate only when the kiln partition has no `relay_cyc` blob,
fail closed on an unreadable one, old copy kept as `zones_config_store.c`
does; the bench board's default partition holds no legacy copy, so it was
never exposed). Owner decision 2026-10-04, implemented: a guard-9 startup failure now BLOCKS a firing (new `startup_guard9` readiness item and `READINESS_GATE_KEY_STARTUP_GUARD9`, refusal text names the failure and says reboot, reflash if it repeats; refused in `readiness_gate_evaluate()` so every start path, including autotune, is covered); a PC-link-watchdog startup failure stays ADVISORY, shown only in the `startup` item.

**The clearing semantics, recorded here because they were only discoverable by
reading `safety_guards.c`:** an S6a trip LATCHES. It does not clear on its own,
a new firing does not clear it, and an ESP reboot does not. Only an explicit
CLEAR_TRIP does — and that clear is REFUSED while the cause persists, because
`safety_guards_try_clear()` (`safety_guards.c:209`) clears the state and
immediately re-runs the guard, and an unwindowed guard with the line still LOW
re-trips on that same tick. So the operator sequence is: identify the source,
remove it, then clear. None of that is currently told to the operator, and the
owner had to ask.

**"Identify the source" was not possible after the fact until 2026-09-24.** A
transient ESP-side fault source (guard 9 stale-tick, or a 1.5 s safety-link
staleness blip) asserts the mainFault line, the Pico latches S6a, and the ESP
then self-clears its own bits at profile stop, leaving no record of which source
fired (incident of that day, `docs/BENCH_TEST_LOG.md`, cause still unproven).
`5754603a` adds a 16-entry fault-source transition ring plus per-source rising-edge
counters in `safety_link.c`, reported on the existing `GET /api/safety/commissioning`
route (`fault_source_edges`, `fault_source_counts`, no new URI) and rendered by
`safety_get_commissioning`; read it before clearing any S6a that did not follow a
dual reflash. ~~Not yet flashed to the bench board.~~ Flashed since (ancestor of `eb83c1ac`, the build the bench ran 2026-10-01).

## M14 — Verification you can trust · *opened and CLOSED 2026-08-28*

Not a feature milestone. It exists because on 2026-08-28 the sentence "tests
pass, build clean, flashed and verified" could be true and worthless, and
almost every defect found that day was something reporting success it had
not earned. **CLOSED, all findings landed** — a `build_kilnfw` wrapper that
reported OK on a failed build, a `flash_firmware` that didn't check the
binary matched HEAD, two stack overflows found via unregistered margins, and
two new CI guard scripts that both caught real violations on their first
run. Full postmortem: [`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#m13m14--fault-reporting-and-verification-findings-full-detail-moved-2026-09-04).
**The same bug class recurred 2026-09-09** (see the header of this file):
`profile_executor` (KilnFW, `379f3fe6`) and `current_task`/`discrete_task`
(SaftyFW, `3afc5ea6`) both overflowed real task stacks with no budget check
registered, same shape as the two 2026-08-28 findings — each fix landed
alongside the missing check (`379f3fe6`'s own budget row; `5b8fc53d` for
SaftyFW). `316967b7` closed the KilnFW-wide gap (28 previously-uncovered
tasks got budgets in one pass), then `c726748e` found even that coverage
overstates its own confidence for indirect-dispatch tasks — read that commit
before treating a green stack-budget run as proof.

## M10 — Instrumentation: make the board tell you when it is wrong · *CLOSED 2026-09-04*

Not a feature milestone. It exists because four separate defects in this
project were invisible for weeks not because they were subtle, but because
nothing on the board was counting the right thing — and in three of the
four, something *was* counting and reported the comfortable answer.
**All findings landed and are hardware-verified.** Full postmortem for each
(route-table overflow, safety-poll false timeouts, DRAM/stack-margin
instrumentation and its own blind spots, truncated-JSON readiness checks,
the heartbeat-contract guard, and the HTTP-concurrency-reset root cause):
[`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#m10--instrumentation-findings-full-detail-moved-2026-09-04).

Owned by [`firmware/KilnFW/TODO.md`](firmware/KilnFW/TODO.md) §§12–13.

## M15 — Architecture hardening · *opened and CLOSED 2026-09-04*

**CLOSED.** All 22 findings from the four-agent architecture review landed
the same day (12 files over the 1500-line rule split move-only, five new CI
drift/lint checks added, the SX1509/DRAM/duty-struct/mode-state/JSONL/
quantize/mcpkit/frame-A findings all fixed) — `build_kilnfw` + 21/21 host
tests green throughout. Informational carry-forward: the Pico is still on
protocol v8, which makes S13's BORROWED-zone indicator unreachable in
practice (fails closed and visibly, not a defect). Full per-item detail,
file maps and the "patterns worth copying" list:
[`docs/COMPLETED_2026-09.md`](docs/COMPLETED_2026-09.md#m15-architecture-hardening-findings-full-detail).

---

## M16 — Source layering and hardware abstraction · *opened 2026-09-05, CLOSED 2026-09-16*

**CLOSED.** Both reorganisations landed: the `drivers/` directory move
(`9f18ca5`, 2026-09-05) and all five HAL phases, and the one item that stayed
open past that — the hardware timing re-check for safety-link reply, display
frame time, and thermo read latency — got its last two live-board numbers on
2026-09-16 (`link_reply_us` measured 2026-09-14; `display_flush_us`/
`thermo_read_us` measured 2026-09-16). Everything named as unmigrated in the
plan (Wi-Fi/httpd/LVGL, OTA partition writes, the SaftyFW bootloader,
`firmware/UnitTestFw`) is an owner-decided permanent holdout, not open work.
Full detail, numbers and bars: [`docs/HW_ABSTRACTION.md`](docs/HW_ABSTRACTION.md).

---

## M17 — The zone graphic: configuration you can look at · *opened 2026-09-18; all five stages landed; WEB-ZONE-14 passes on the bench through the runner (2026-10-03)*

An owner request, and a specific kind of instrument rather than decoration. At
the top of the **web** zones page sits a cartoon of a stacked kiln — octagonal
brick ring sections on a tube-steel stand with a hinged lid, no controller box
and no branding of any kind — drawn with exactly as many rings as
`thermo_count`, annotated per ring with the heaters, thermocouple and current
sensor that zone is configured for, in icons *and numbers*, plus icons for any
extra relays. Errors and warnings appear as badges that open detail on click.
A second, smaller piece: extra relays gain a **device type** — damper, outlet,
valve, fan, light, other — a fixed code-defined enum, one byte per relay,
rendered as a dropdown.

The point is at-a-glance confirmation that the right settings exist, which sets
an unusually harsh acceptance standard: **a graphic that renders plausibly
while the configuration is wrong or unknown is worse than no graphic**, because
the operator stops checking the fields under it. The plan's controlling section
is the one that decides how "unknown" and "not reported" are drawn so neither
can ever read as "configured and healthy", and its negative test is the one
that guards it — feed the renderer a response with the sensor associations
deleted and assert the unknown glyph appears and no configured-state icon does.
A well-meaning "sensible fallback" is exactly how this feature turns into a
confident lie.

**Decided, so they are not re-opened:** web only — the LCD zones page is
explicitly out of scope, it is 480x320 and must not scroll. The artwork is
inline SVG generated from the zone count inside `zones_page.html` itself, which
is one `EMBED_TXTFILES` blob, so a separate asset would cost new embed, gzip
and route plumbing to save bytes it would not save. The data contract extends
`GET`/`POST /api/zones` by a single `relay_types` array rather than adding a
route; **no httpd stack buffer and no zones JSON buffer is enlarged**, and the
graphic contributes zero bytes to any response because it is built in the
browser from numbers already on the wire. The relay device type lives in
`relay_names_cfg_t` with its own `RELAY_NAMES_CFG_VERSION` bump — **not** in
`zones_cfg_t`, even though a zones-schema bump is now authorized for the
parallel CT-channel work, because cosmetic per-relay data should not share the
PID gains' rollback fate.

**The one blocking hazard, and it was a data-loss one — CLOSED by stage 1,
2026-09-18.** `relay_names_validate()` silently discards the entire blob on any
version mismatch, resetting every relay name to blank, and only one version of
that blob had ever existed so no migration function existed for it. Bumping it
without writing one would have wiped every operator-entered relay name on the
next firmware update, with no notice. The migration landed in the same commit
as the bump, with the host test that proves a real v1 blob (frozen v1 layout,
v1 CRC) still yields every name under v2 firmware — negative-tested by breaking
the name copy and confirming that test goes red.

A second instance of the same hazard, not in the original plan, was found and
closed alongside it: the generic `pref_cfg_fs` bridge to the `cfg` filesystem
is parameterised by one fixed item size, so a v1-length *file* would have been
dropped silently rather than migrated. `relay_names_load()` now upgrades such a
file in place at the same rev before the divergence tie-break runs, with its
own host test. Inert on the bench at the time this was written — no board
mounted `cfg` yet; **superseded 2026-09-21**, the bench board (`8ab3b81a`)
now has `cfg` mounted and populated (7 files, confirmed via `GET
/api/cfgfs`), NVS still authoritative.

**Stage 1 landed**: `relay_device_type_t` (with `unset` as enum 0), the
`types[]` array, `RELAY_NAMES_CFG_VERSION` 1 → 2, the frozen
`relay_names_cfg_v1_t`, both migrations, and the accessors. **Note the
accessor names**: `zones_config_get/set_relay_device_type()`, because
`zones_config_get/set_relay_type()` already exists and means something else
entirely — the zone's *switching hardware* (SSR/contactor/mercury) behind the
relay-life budget. Two meanings of "relay type" now coexist; the collision
surfaced only as a duplicate-definition compile error.

Two faults the front end genuinely cannot see are recorded rather than faked:
there is no per-zone heater-load fault (only `ct_warn_mask`, which is silent on
any zone whose normal current was never measured, and which cannot assert at
all on this ~4 W fixture), and there is no live per-channel CT presence or
calibration-health flag as distinct from the config fields. The three questions
that were open for the owner are all answered as of 2026-09-18 and recorded in
the plan's section 10: an un-set relay type **does** get its own enum value 0,
`unset`, so a migrated board says "nobody has told me what this relay does"
rather than quietly claiming "other" (built in stage 1); a global safety trip
is drawn as **one banner across the whole graphic**, never per-zone badges; and
the per-zone heater-load badge **ships dormant and labelled "not measured"**
rather than being deferred.

Full detail, five-stage landing sequence and test strategy:
[`docs/ZONE_GRAPHIC_PLAN.md`](docs/ZONE_GRAPHIC_PLAN.md).

**Stages 3–5 CLOSED 2026-09-18 — the graphic itself now exists.** A cartoon
kiln sits at the top of the web zones page, drawing one glowing ring section
per configured zone from `thermo_count` — z0 top, z2 bottom — annotated with
each zone's heater relays, thermocouple channels and CT, plus icons for any
extra relay (derived as any relay bit no zone's `relay_mask` claims, never a
declared list). Every annotation has three renderings, not two: configured,
deliberately none, and not reported. Badges carry click-popups saying what they
mean and at what scope. A safety trip draws ONE banner for the whole kiln,
keyed to the live latched `diag_state` rather than the last trip event — the
bench board reports a ~39-minute-old `trip_reason` alongside a healthy live
state, which an event-keyed banner would have painted as a permanent false
trip.

**Owner corrections, 2026-09-18.** Two things the drawing got wrong once it
was in front of the owner. The large orange slabs under the top rim and at the
foot of each upper ring — the per-ring `kg-glow` ellipses, mostly painted over
by the ring bodies so only their top arcs showed — are gone; the small orange
heater indicator circles stay, one per ring. The lid was drawn before the rings
and floated above them on its own geometry, reading as an open ring rather than
a lid: it is now emitted last, in the body's own projection (same centre axis,
same `rx`/`ry` arc as the ring rim), filled with the card background so it
reads as a solid cap. `tools/check_zone_graphic_render.ps1` grew assertions for
all three facts and each was negative-tested by sabotage and a hand restore.

The same pass answered a second owner request about the settings below the
graphic: each per-group inheritance selector now shows or hides a bordered
frame containing exactly the fields that selector governs, visible only while
it says "Custom settings for this zone". Hiding is the element's own `hidden`
property, never an inline display style, and submission semantics are
unchanged — an inherited zone already saved through the terminal zone's stack.
`firmware/KilnFW/App/test/test_zones_group_frames.js` covers the rule,
including that zone 0's frames never hide.

**Stage 2 CLOSED 2026-09-18 — the type is on the wire and settable.**
`"relay_types"` is reported by `GET /api/zones` as one small integer per relay,
dense and 0-based like `relay_names`; `relay_type_N=` on the `POST` stores it,
refusing an out-of-range or non-numeric value with a 400 rather than coercing it
to `UNSET`; and each unowned relay gained a device-type dropdown beside its name
field, with `UNSET` ("not set") a real selectable choice that renders as the
unknown glyph. Measured cost: 24 bytes on a max-width response (6624 → 6648
against `json_cap` 7360), so no zones JSON buffer and no httpd stack buffer
grew. Web only; the LCD gained nothing. Not yet verified on hardware — the
set-over-HTTP/reboot/read-back check still needs a board flashed with it.

The controlling requirement is the plan's section 6: a graphic that renders
plausibly while the configuration is unknown is worse than no graphic. So the
render function is a pure JSON → HTML-string function with DOM insertion kept
separate, and `tools/check_zone_graphic_render.ps1` drives it under node
against fixture JSON — asserting that ring count follows configuration, that
zone order is top-down, that a missing field renders as unknown rather than
taking the page's own form default (`thermo_mask = 1 << i`), and that an
invalid config emits **no `<svg>` at all**. Both of those last two were
negative-tested by sabotage, hand restore and a re-run.

Colour never carries a badge's meaning alone: each badge gets a shape-distinct
glyph (octagon for a fault, triangle for a warning, dashed hollow circle for
unknown) plus an SVG `<title>` and the click-popup text. The two new badge
rules are therefore recorded in
`firmware/KilnFW/App/test/ui_status_color_allowlist.json` with that call-site
cue written out, which is what `check_ui_status_color.ps1` asks for — it can
see the CSS shape but not the JS-injected glyph.

Cost: +29,273 bytes raw, **+9,480 gzipped** on the embedded page — over the
plan's own 12 KB / 4 KB budget, recorded as a measured overrun in
[`docs/ZONE_GRAPHIC_PLAN.md`](docs/ZONE_GRAPHIC_PLAN.md) §5 rather than
restated. No httpd stack buffer and no zones JSON buffer grew; the live half
rides the page's existing 3 s `/api/status` poll instead of adding a fetch.
Initially not hardware-verified (another task owned flashing; only the render function against real captured board JSON). Since then web suite
`20261003T224226Z_web_web_410c346c` ran 26 PASS, 0 FAIL, and WEB-ZONE-14 now passes through the runner, not only by hand (`docs/BENCH_TEST_LOG.md`).

---

## M18 — Full commissioning of the dev board · *opened 2026-09-21*

Owner instruction, 2026-09-21.

- Fully commission the bench board (both processors at HEAD, diverged
  config/filesystem items reset) and test every web function possible with
  the current dev hardware.
- Enumerate all web functions/buttons/options (every page, every control)
  into `docs/COMMISSIONING_TEST_MATRIX.md` (being written in parallel; link
  it) and mark each: testable on dev HW / hardware-gated.
- Test order, owner preference: (1) backend first via HTTP API and MCP
  facade, (2) then through the web interface (headless Chrome), (3) then LCD
  functions (touch injection + camera numeric sampling).
- Record results per function in the matrix; a failure becomes its own
  ROADMAP row.

**2026-09-21 bench findings, blocked/owner-gated:**

1. Web auth record rewrite: board already has an admin record; only paths
   are old password (unknown) or physical reset gesture (E-stop asserted
   then four LCD corner taps, `docs/WEB_AUTH_PLAN.md`). Owner-gated, needs
   hands at bench.
2. E-stop false verification record: CLEARED 2026-09-21 by
   `debug_reset(peer="pico")` — `get_readiness()` now correctly reports
   `estop_verified` as `not_done` (board-state fact, no commit).
3. Live-edit bench exercise: kilnctrl MCP tools landed (`bb61aac9`, fixes
   `c7d57ecc`/`75641b82`) — `profile_live_get`/`fork`/`edit`/`decide` for
   `/api/profile/live`'s five routes. **Bench exercise PASSED, 2026-09-29**
   (`docs/BENCH_TEST_LOG.md` Test A): short 45/48C firing, fork, in-bounds
   edit accepted, out-of-bounds edit refused 400, `zone_mask` change on the
   running segment refused 409, discard, stop — no trip, no reboot.
4. LCD blue profile button: CLOSED by owner decision, 2026-09-21 — code
   review of `UI_THEME_ACCENT_BLUE` accepted as sufficient given the
   camera's specular-glare limit on this region. **Addendum, 2026-09-23:**
   numeric sampling of this same button found and fixed a global MADCTL
   R/B swap (RGB `0x00` -> BGR `0x08`, `st7796_panel.c`); the glare
   confound on this region is still noted and unresolved. **Confirmed same
   day** with a second, independent R/B-asymmetric colour read away from
   glare, both directions matching BGR.
5. Zero-caller sweep deletion: DONE (`51effca5`) — 11 keep, 12 delete.

**2026-09-21 landings:**

- New kilnctrl MCP tools on main: `get_readiness` (`d7c32aac`, read-only
  `GET /api/readiness`); `profile_live_get`/`fork`/`edit`/`decide`
  (`bb61aac9`, `c7d57ecc`, `75641b82`); `flash_firmware()`
  `erase_partitions`/`confirm_erase` for the commission-flash NVS reset
  (`050baac7`).
- Web auth credential recovery, owner decision: erase the `nvs` partition
  via `flash_firmware(erase_partitions=...)` (`050baac7`) during the
  commission reflash, then bootstrap `web_auth_setup` from env vars.
  Done: `web_auth_setup` MCP tool landed and review-fixed (`2b46b1a8`).
- Login backoff ladder (owner decision 2026-09-21: fast first login, then
  5/10/30/60/300 s per IP, off-subnet clients pooled) — Done, landed and
  review-fixed (`8ab3b81a`).
- Done: `docs/COMMISSIONING_WEBUI_RUNBOOK.md` (`bb95e3ed`, review fix
  `58914003`) and `docs/COMMISSIONING_BACKEND_RUNBOOK.md` (`2c3d9787`,
  review fix `f2432e0c`).
- Done: reflash + NVS erase + bootstrap, 2026-09-21. ESP flashed to
  `8ab3b81a` with only the `nvs` partition erased (`flash_firmware(erase_partitions=...)`;
  `wifi`/`kiln`/`profiles` NVS namespaces untouched); `web_auth_setup` bootstrapped
  the admin record from env vars (web auth enabled, LCD auth off); login now
  answers 200 in ~0.9 s. Session timeouts (web 30 min / LCD 10 min) were
  restored to their correct values by `0edb60c9`/`9c4938fe` after
  `web_auth_setup` had persisted the `-1` never-expire sentinel from the fresh
  NVS erase. Pico unchanged at `a57d0138`. Board reachable at `192.168.1.156`.
- **Original blocker's two root causes both fixed on `origin/main`,
  2026-09-21:** `22b080bd` makes SaftyFW refuse an erase/program that
  overlaps its own running flat image (new state 9,
  `REFUSED_RUNNING_IMAGE_OVERLAP`); `27c25d44`/`68e0a4db`/`987050f6` scope
  SaftyFW's embedded build identity to the trees it actually compiles
  instead of repo HEAD, which is what made an ordinary KilnFW-only commit
  look like a SaftyFW change and trigger a spurious auto-update in the
  first place; `c48c9b4a`/`581f2679`/`cba52447` add the ESP-side state-9
  handling, a readiness text fix, and (compile-time, default **off**)
  `PICO_AUTO_UPDATE_ASSUME_BOOTLOADER_PRESENT`. With the kill switch at its
  default of 0, auto-update does not run at all in a normal build, so the
  4096 B `pico_auto_updat` task-stack overflow that started this was
  unreachable with the kill switch off. The stack itself is now raised to
  8192 B, 2026-09-21, owner-authorized (see the owner-decisions block
  below). None of this has been re-verified on hardware yet (no reflash
  since these landed).
- **M18 read-only sweeps done, 2026-09-21** (see the top-of-file entry
  above and `docs/COMMISSIONING_TEST_MATRIX.md`): 48/48 backend Class A
  rows PASS, 19/19 web-UI read-only rows PASS, against the still-running
  `8ab3b81a`/`a57d0138` pair. Remaining, in owner's stated order: reflash
  both boards to HEAD (needs the owner decision below first, since the
  stack overflow this uncovered is still live in source), acknowledge the
  standing `pico_auto_updat` crash report, then Class B/C backend rows, web
  UI write rows, and LCD rows.
- **M18 Class B backend rows done, 2026-09-21** (see the top-of-file entry
  above): 14/32 rows PASS initially, then a continuation pass ran the 9
  remaining rows — 1 more PASS (B30), 3 BLOCKED (B6, B9, B17), and one FAIL
  finding across 5 rows (B19–B23: kiln_configs store quarantined at boot).
  All 32 Class B rows are now either PASS, BLOCKED, N/A, or a diagnosed FAIL
  — none left NOT RUN. Class C (28 rows) deliberately deferred to the owner
  for row-by-row authorization rather than run as a blanket batch; most rows
  fall under this project's standing hard safety rules (estop-verify,
  reflash, real firing, unsafe relay drive). Remaining: owner authorization
  for Class C scope, a fix for the quarantined kiln_configs store, then web
  UI write rows and LCD rows.
- **M18 Class C backend rows, owner-authorized subset, 2026-09-21** (see the
  top-of-file entry above): ran the 16 owner-named rows (C1, C2, C9, C10,
  C11-C20, C27, C28). 2 PASS, 1 partial (C28 write-half blocked by tooling
  permission, not the board), 12 BLOCKED — 9 from the never-verified E-stop
  interlock (needs C5, still owner-gated), 4 from the safety processor's
  ARMED/GRACE config-write gate (needs a Pico reset to open, which this run
  could not do). One rule violation occurred and is fully disclosed in
  `docs/BENCH_TEST_LOG.md`: an unintended `debug_reset(peer="pico")` call
  during gate investigation reset the Pico despite an OpenOCD-level error
  (`boot_id` 159→178); no trip or config change resulted, and the opened
  grace window was deliberately not used to push through the blocked C17-C20
  writes. Remaining: C3-C8/C16/C21-C26 stay owner-gated; C17-C20 need either
  an owner-authorized Pico reset in a future session or a different
  safety-processor write path.
- **M18 Class C owner-authorized rows, 2026-09-21 (continuation)**: owner
  authorized C5, a deliberate Pico reset, and C3-C8/C16/C21-C26. C5 PASS,
  unblocking C9-C15 (all PASS: profile/live fork/edit/decide chain,
  firing stopped clean); C17/C19/C20 PASS (GRACE window reopened via a
  second deliberate reset); C18 BLOCKED (`CONFIG_KILNCTL_DEV_TOOLS` off on
  this build); C10 PARTIAL (aborted before the 4-hour full accept, to keep
  the heat run short); C3/C4 PASS (danger mode in/out clean); C25 PASS
  (backup export/import no-op round trip); C2 read-half PASS; C1/C9/C6/C16
  NOT ATTEMPTED (time-boxed out, not declined). C7/C8/C21/C22/C23/C24/C26
  DECLINED with disclosed reasoning: C7/C8/C21/C22 conflict with this same
  authorization's own "still forbidden: reflashing / acknowledging crash
  reports"; C23/C24 have no safe restore path while reflashing is
  forbidden; C26 rests on a stale runbook premise (`cfg` is now mounted and
  populated with 7 files, not inert). No board defect found; every
  BLOCKED/DECLINED outcome traces to build config, rule-text conflict, or a
  stale premise. Remaining: C1/C9, C6, C16 for a follow-up session; C7/C8/
  C21/C22/C23/C24/C26 need an owner ruling on the authorization conflict
  before any future attempt.
- **M18 web-interface class, first LIVE run, 2026-09-21**: ran
  `web_commission_row.py` (`tools/PcTools/src/kilnctrl/web_commission_row.py`)
  in live mode against the real board for the first time — previously only
  exercised by its own pytest suite. One login only, cookie reused for the
  whole class. All 12 wired rows run (W2/W6/W15/W16/W28/W48 PASS; W1
  PARTIAL — the driver's own login POST/session read-back passed but the
  login *form* was not submitted, see the matrix row; W3/W4
  FAIL-EXPECTED — no last-run/trip state to act on; W5/W29 skipped, both
  real writes with no safe restore path or forbidden by rule; W30 found a
  real driver defect — see below). Also drove 10 additional read-only
  page-load rows by hand through the same CDP path ahead of their `Row()`
  entries being added (W7/W21/W23/W25/W37/W39/W41/W43/W46/W49), all PASS.
  Three driver defects found and fixed (the first two during the run, the
  third in review of it): (1) `run_row_live()`
  logged in on every call — a class-wide sweep would have logged in once
  per row, against the one-login rule; added an optional `cookie` parameter
  so a caller can log in once and reuse it (new tests in
  `test_web_commission_row.py`). (2) `_web_commission_cdp.mjs` had no
  handling for native `window.confirm()` dialogs, which several controls
  route through (`app.js`'s `kcConfirm` is literally `window.confirm`) —
  the click's `Runtime.evaluate` hung for the full 20 s timeout with the
  renderer frozen on the dialog. Fixed by handling
  `Page.javascriptDialogOpening`: answered OK only for a row this driver
  classifies as a write/owner-gated action (`--accept-dialogs`), dismissed
  otherwise, and logged with its message either way — the same dialogs gate
  Danger Mode and the relay lifetime-cycle reset, so a blanket accept was
  not safe for a driver that must stay read-only unless the row is
  authorized. (3) W30's actual write (`POST /api/watchdog_cfg`) lost a race
  against the script's fixed post-click wait and immediate Chrome teardown,
  so the value never landed (confirmed unchanged via read-back); fixed in
  review by giving a row an `expect_post` path and having the CDP script
  wait, bounded, for that request to complete
  (`Network.requestWillBeSent`/`loadingFinished`) before screenshotting and
  teardown, with a bounded network-quiet wait for rows declaring none.
  Unit-tested only at this point; no live re-run of W30 is recorded in this file (check `docs/BENCH_TEST_LOG.md` before relying on the write landing). No board defect
  found; uptime rose monotonically with no trip/reboot/firing throughout.
  Full detail, per-row evidence, and defect writeups:
  `docs/BENCH_TEST_LOG.md`'s "M18 web-interface class, first LIVE run"
  section; matrix rows annotated in `docs/COMMISSIONING_TEST_MATRIX.md`.
  **2026-09-21 update**: those 10 by-hand rows (W7/W21/W23/W25/W37/W39/W41/
  W43/W46/W49) plus one new write row, W31 (ramp-assist toggle, a single
  click on a stable id with no text entry, `expect_post="/api/ramp_assist"`,
  same restore-before-leaving shape as W30), now have `Row()` entries in
  `web_commission_row.py`, each with its own unit test in
  `test_web_commission_row.py` (73 tests passing, up from 41). `ROWS` now
  covers 23 of 51 runbook rows. Remaining unwired rows all need in-page
  text entry the CDP driver cannot do (click-and-screenshot only, no form
  fill) or are owner-gated/destructive: W8/W9/W10 (profile
  create/delete/favorite), W16-style edits with a real new value, W22/W38/
  W42/W50 (field-edit-then-save rows), W45/W51 (destructive
  import/Wi-Fi-forget), and the heat/E-stop/OTA/auth/Pico-reset rows named
  in the task's owner-gated list.
  **2026-09-21 further update**: added a `fills` primitive to
  `_web_commission_cdp.mjs` (a list of `{selector, value}` pairs applied via
  `Runtime.evaluate` setting `.value` and dispatching `input`/`change`
  before the click) and a matching `fills` field on `Row`, then wired W22
  (safety config's `#pcLink`), W38 (display brightness `#kcDpBrightness`)
  and W42 (kiln config save-as-new + delete, a dedicated
  `_run_kiln_config_create_delete` shape) — each reads its current value
  via `verify_endpoint` first, fills a distinct test value, confirms the
  change, then restores the original value (or, for W42, deletes the
  throwaway config it created) with a second POST plus read-back, all
  inside the row so nothing persists on the board. `ROWS` now covers 26 of
  51 runbook rows (89 tests passing, up from 73). W8/W9/W10 stay unwired:
  profile delete/favorite act on dynamically-rendered per-row buttons with
  no stable id, so a single fixed-selector fill risks hitting the wrong row
  or leaving stray data; the segment-builder shape needed for a real
  profile create is out of scope for one fills list. W50 stays unwired for
  a different reason than the others in its old group: its fields
  (`/api/unit_pref`/`/api/settings/tz`) only exist after client-side
  setup-wizard step navigation, which `fills` cannot drive (not a
  Wi-Fi-related skip). Results for the three new rows are NOT RUN — no
  bench access this pass; matrix updated in
  `docs/COMMISSIONING_TEST_MATRIX.md`.
  Review follow-up, same day: the CDP `fills` primitive now reads the
  assigned `.value` back before dispatching events and fails hard if the
  element rejected it (an unpopulated `<select>` keeps `''`, so W42's
  delete would otherwise have clicked on whatever the page's own fallback
  selection landed on), and `Row` gained `guard_fields` -- the other keys a
  whole-form Save posts alongside the edited one, snapshotted before the
  first Save and re-checked after the restore, since `restore_from_field`
  only ever puts the edited field back (95 tests).
  **Live run 2026-09-21 at 33124aa8 (fa8b449b):** W22 PASS, W38 PASS, W42
  FAIL. Root cause (docs/audits/w42_kiln_config_create_2026-09-21.md): the
  runner generated a 37-character throwaway config name against firmware's
  23-character `KILN_CFG_NAME_MAX_LEN`, so the create POST was correctly
  refused 400 and the runner only saw the generic "write did not land";
  page and firmware behave correctly. **Runner-side fix landed 2026-09-21**
  (`79f70f04`, `ea05886d`, `9c02787d`): the throwaway name is now
  `kc_test_<epoch>` (18 chars, under the 23-char limit) and the create step
  checks the POST status via the CDP driver's `post` field. W42 stays FAIL
  until re-run live (a re-run is in progress).
  **Runner redesigned 2026-09-21** (`e862a35a`): W42 now matches
  firmware's active-slot behavior -- `/api/kiln_configs/apply` is a real
  two-processor swap, not bookkeeping -- rather than the create/delete-
  same-slot shape that could never pass against the intentional H5
  backstop (deleting an active config is refused 400; see the delete-half
  FAIL below). **Live re-run 2026-09-22 on ESP `08f1c451`: board panicked**
  ("A stack overflow in task kiln_cfg_swap has been detected"), nothing
  moved, crash report left unacknowledged (`b024b33c`); firmware fix in
  flight, not landed. **W42 stays FAIL.**
  **Correction, 2026-09-21** (`459f692b`): C1/C9/C16 were already PASS
  earlier the same day; the doc's stale NOT-ATTEMPTED premise for those
  three was wrong, not the board -- corrected, no re-run needed. Board
  left with one harmless, byte-identical, currently-undeletable
  throwaway config (id=4, `kc_test_<ts>`).
  **W50 wired 2026-09-21** (`d19620aa`, `14e2324b`): setup wizard step 1
  deep-link (`#step=1`) now automated (flips `temp_unit`, restores it,
  verifies no collateral tz drift). W8/W9/W10 (profile create/delete/
  favorite) stay unwired -- no stable per-row ids the CDP driver's
  selector kinds could target -- **wiring now in progress** in a
  separate, not-yet-landed change now that `ccec2150`/`eec3e04b` added
  aria-label/css selector kinds and a `--steps` runner to
  `_web_commission_cdp.mjs`, plus a new standing check
  `check_web_commission_cdp_driver.ps1` (node/Chrome-gated, SKIPs
  cleanly without them) wired into `run_all_checks.ps1` phase 3;
  discovered check count 128 -> 129. `ROWS` covers 27 of 51 runbook
  rows as of this entry.
- **M18 web-interface class update, 2026-09-22**: W8/W9/W10 (profile
  create/delete/favorite) wired into `web_commission_row.py`
  (`23434e2d`, `f5a793ce` -- the latter fixing a W9 cleanup gap where a
  failed-looking create can still land on the board). `ROWS` now covers
  30 of 51 runbook rows. W8/W9/W10/W50 are wired; W8 and W50 later PASSED live 2026-09-22 (entries below), W9/W10 are still waiting on the owner's go-ahead after a classifier refusal.
  W42 stays FAIL, pending the `kiln_cfg_swap` stack-overflow fix
  (`76b78802`, in review) -- see the kiln_cfg_swap entry below.
- **kiln_cfg_swap stack overflow, found live 2026-09-22**: a live W42
  re-run on ESP `08f1c451` panicked the board ("A stack overflow in task
  kiln_cfg_swap has been detected") on `POST /api/kiln_configs/apply`;
  crash report left unacknowledged (`b024b33c`). Fix `76b78802` is in
  review, not yet flashed -- no `/api/kiln_configs/apply` call until it
  lands and is confirmed on hardware.
  **Fixed and flashed 2026-09-22** (`7e659e55`, `faae8492`, `987b84a6`;
  audit `docs/audits/kiln_cfg_swap_stack_overflow_2026-09-22.md`): the
  three scratch buffers causing the overflow moved to per-job internal-heap
  allocations, dropping internal DRAM `.dram0.bss` by 8496 B versus the
  static-buffer draft. ESP reflashed from a clean worktree to `7dcde0dd`
  (`flash_firmware`, verify passed, `boot_guard_reset` verified,
  internal heap free 25187 -> 35487 B); Pico untouched at `05f1ab1f`
  (stamp `987050f6`). The pending crash report was acknowledged
  (`crash_report_ack`). W42 re-run live: **PASS**, no reboot. See
  `12762a50`.
- **M18 web class, 2026-09-22 live results**: `41047846` wired W11/W18/
  W20/W33 plus a guarded-click helper and a W42 pre-read guard; `ROWS`
  now covers 34 of 51 runbook rows. Live run against `7dcde0dd`: W42,
  W50, W11, W18, W20, W33 all **PASS**. W8 (profile delete, first live
  run) **FAIL** -- the CDP driver's delete-button aria-label selector was
  not found on `/profiles`; a runner/page selector mismatch, not a
  firmware defect, fix in flight. W9 and W10 were correctly refused
  (not run) since they detected W8's leftover config first. 17 rows
  remain unwired by rule: W12/W13/W14 need a live firing; W17, W19, W24,
  W26, W27, W32, W34, W35, W36, W40, W44, W45, W47, W51 are the
  remaining owner-gated/destructive/no-stable-selector set. Full detail:
  `docs/COMMISSIONING_TEST_MATRIX.md`'s 2026-09-22 entry.
- **M18 web class update, 2026-09-22 ~04:00Z**: W8 root cause was the CDP
  driver clicking before the page's async `refreshAll()` had rendered, not
  a firmware defect; fixed with `clickWithRetry`. Re-run live against ESP
  `63a48ab3`: W8 **PASS**. Web class now 35/51 PASS wired. W9/W10 (profile
  delete rows) still never run live: a permission classifier refused the
  previous agent's retry, waiting on the owner's explicit go-ahead.
  Re-run 2026-09-22 at harness `63b62945` after the W20 idle-gate fix
  (done/aborted count as not running) and W50 POST-status grading: W20,
  W50, W8 all **PASS** live, no reboot, board state restored. Also landed:
  `kiln_config_apply` MCP tool (`2b9752ff`, kilnctrl facade now 180 tools,
  distinguishes the interlock 428 from the hardware-differs 428) and
  OT-P05 unreadable-vs-absent trip state (`4499314f`).
- **Owner requests 2026-09-22**: (1) 401 UX -- landed `87d3017b`: no
  "authentication required" page; an unauthenticated page GET 302s to
  `/login?return=` (open-redirect guard covers backslash); insufficient
  role on a page 302s to `/?admin_required=`, an API call gets 403 with
  `X-Kiln-Auth-Reason: insufficient_role`; `app.js` shows an admin-login
  modal and retries once on success; a 429 shows `Retry-After`. Follow-up:
  modal accessibility -- closed (this session): a shared `kcModalStack`
  (push/pop/isTop by id) now covers the confirm/alert modal, the login
  modal, and the forgot-password modal uniformly, so Escape only ever
  closes/cancels the topmost one regardless of which pair is stacked or
  which modal's `document` keydown listener registered first (previously
  only login-over-forgot-password was handled); a shared
  `kcFocusFirstEmpty` helper focuses the first empty field on open
  (username else password on login, username else the TOTP code field on
  the reset step, which now also carries over the login username).
  Focus trap and focus-restore-on-close were already correct and already
  covered by tests. Retrying through the safety-ack wrapper is not a
  defect: the retry already carries the ack (`app.js` `retryOnce()` and the
  comment at the 403/401 handlers), pinned by `test_fetch_auth_ack.js`, which
  `check_page_js_tests.ps1` runs. (2) Session/LCD timeouts -- already implemented
  (`web_auth_session.c`, `lcd_auth_state.c`); web timeout verified live
  PASS 2026-09-22, LCD timeout SKIP (no PIN set on bench); see `b3426467`.
  (3) `kiln_configs` apply reported `diverged=true` on a successful
  no-op self-apply: the post-swap clause read the ESP's own zeroed crc
  cache tag (`docs/audits/kiln_config_self_apply_diverged_2026-09-22.md`,
  `c3639d07`); fix in review with two required fixes being applied (a
  mutex creation race, and a "heaters disabled" log overclaim), then flash
  and re-apply on the bench.
- **check_kiln_auth_config_isolation.ps1 false positive, fixed `4a07a4ef`**:
  the check misread `diagnostics_http.c`'s refusal lines as a violation;
  suite was red at origin/main from `f564bf03` until this fix landed.
- **Bench reflash, 2026-09-22 ~04:00Z**: ESP reflashed to `63a48ab3` (flash
  verified, ELF archived as `KilnCtrl-da119321dcbb.elf`); Pico unchanged at
  `05f1ab1f` build.
- **C6 Wi-Fi factory-reset driver-storage self-check, 2026-09-22**: ran on
  hardware at `63a48ab3` -- serial log showed `nvs`/`net80211` key count 0
  before `esp_wifi_restore()` and 0 after. Verdict PASS for the leak, with
  the caveat that before=0 means the erase path was not exercised (RAM
  storage mode in `wifi_prov.c`). Detail:
  `docs/audits/wifi_factory_reset_driver_storage_2026-09-21.md`. Do not
  re-dispatch.
- **Silent host-test build regression, 2026-09-22**: `0edfb313` dropped
  `nvs_entry_find`/`next`/`release_iterator` stubs, breaking the KilnFW
  host-test build silently; fixed in `032651c0`. A `run_all_checks` gate
  for the KilnFW host-test build landed 2026-09-22 (`a7088abc`,
  `check_00_kilnfw_host_tests.ps1`, phase 2, isolated per-PID build dir,
  excluded under `-Fast`; 130 checks discovered, 56/56 executables).
- **Process note, 2026-09-21/22 evening:** every code review this window
  was done by a sonnet reviewer because opus returned HTTP 500 on every
  attempt. **Opus re-review complete, 2026-09-22**: `978a5a2a`/`3db48d8a`,
  `bea1d8b1`, `acb1f970`/`0f96c570`, `17a4dff0`, and the kiln_cfg_swap fix
  chain above are all clean except one real defect -- the 428
  hardware-differs message lacked a sentence separator and filled its
  192-byte buffer exactly -- fixed with 256-byte buffers in all three
  callers, pushed as the `81a95b03` range.
- Tooling: `d473811a`..`502e69a5` centralized the default HTTP host
  (`KILNCTL_HOST` env var, opt-in last-seen cache, guaranteed AP fallback,
  atomic settings writes); the kilnctrl MCP server was restarted at
  `502e69a5`; `KILNCTL_HOST=192.168.1.156` is now set in User scope.
  `0956c0d1`/`06ac13cd` add a device-side log line when the login endpoint
  refuses with 429.

**Owner decisions open, 2026-09-21:**

1. **Decided 2026-09-21:** `pico_auto_updat` task stack raised 4096→8192 B
   (this commit) — the measured ~3104 B static ceiling excluded flash/NVS
   internals the embedded-staging path calls into, which is what actually
   overflowed on hardware. Owner: "Raise the stack and dont ask for
   permission in the future."
2. **Decided 2026-09-21:** readiness status for the auto-update gate while
   it is compiled off stays `ok` with the existing "deliberately_off" text
   — owner kept it as is.
3. **Moot as of 2026-09-22:** `KILNCTL_AP_PASSWORD` is now set in User scope. Owner directed a dedicated bench AP test password be created and set in User scope; that has been done. Whether `boot_guard` is clear as of the most recent reflash is not yet observed (see the 2026-09-22 correction above).
4. Whether the next commission reflash should reset NVS more broadly than
   just the `web_auth`-recovery erase already done 2026-09-21, given the
   `zones_cfg`/config-schema rollback hazards documented in CLAUDE.md. Still
   open.

**M18 items still open** (the rest of the 2026-09-21..2026-10-04 narrative, all landed, is in
`docs/COMPLETED_2026-10.md`, "M18 commissioning narrative"):

- [x] Code fix landed (2026-10-05, `31da9bf6`; PC-side `still_halted`/`allow_dark_rereset` guard in `mcp_server_debug.py`); the S6b clear was done 2026-10-05 (`c39ab79c`). Only a bench re-verify of the dark-board case remains (it did not recur in 25 resets). Original report, 2026-10-01: after a double ESP reset the first reset left the board
  unreachable over UART and HTTP for minutes, then an S6b (reason 7) trip latched
  (cleared once with owner authorization, stayed clear). Reproduced 2026-10-04 on a SINGLE
  `debug_reset(peer="esp")` (board dark about 69 min, no UART boot banner, black LCD;
  recovered by one `debug_reset(..., allow_dark_rereset=True)`; see
  `docs/BENCH_TEST_LOG.md`, 2026-10-04 dark-board section). The stale-serial-session
  theory is ruled out; the cause is on the OpenOCD/`debug_reset` side (core left
  halted after a software core reset), not firmware, and the S6b that results is
  expected after more than 120 s of silence. Open steps: (a) the owner clears the
  S6b now latched on the bench (reason 7, mask 0x0040; relays off, link up); (b) fix or harden `debug_reset` so a run-mode reset verifies the target actually resumed (PC-side fix landed 2026-10-04 (`8c2beee5`, `a136a54a`, `1c9e28a4`): `debug_reset` prints `KCTL_RESET_ISSUED` after `reset run`, polls each target's `curstate`, resumes a still-halted core once and fails loud (`still_halted` in history.jsonl, honoured by the dark-rereset guard) if any target is not `running`; `debug_read_registers`/`read_memory`/`read_symbol` wrap their dump in `catch` so the resume tail always runs and a failed resume is surfaced; the ESP register list is Xtensa (`pc ps a0..a15`). Unit-tested against mocked OpenOCD only; live verification on the bench waits for the kilnctrl MCP server restart (blocked on the main-tree fast-forward, owner item); the S6b clear in (a) was done 2026-10-05 under owner authorization, `c39ab79c`). Bench 2026-10-05 (`docs/BENCH_TEST_LOG.md`, 2026-10-05 section): one `debug_reset(peer="esp")` on a healthy board ran clean on the new server (both cores `running`, HTTP and UART up at 20.9 s, no trip), so the healthy path is live-verified; the dark-board failure did not recur, so this stays open for that case, and the `KCTL_RESET_ISSUED` marker is not printed in the tool's text output); **fixed 2026-10-05 (`31da9bf6`)**: root cause is OpenOCD's `esp32s3_soc_reset` stub intermittently not completing the SoC reset (cores left halted at 0x403C8908 = `call_start_cpu0` with a stale IBREAKA0, or in ROM), which a `resume` can never recover; `debug_probe.reset` now re-issues halt-all + `reset run` in the same session (bounded, 2 retries) before the fallback resume. Bench: 25 resets, 0 dark, 8 needed one retry (`docs/BENCH_TEST_LOG.md`, 2026-10-05 debug_reset section). `info_uart_bridge`'s 176 B free-margin drop on `eb83c1ac` is not a code change (static review 2026-10-03):
  `111b1b6f..eb83c1ac` touched `uart_bridge_info.c` only for the 3584 -> 4096 stack literal and comments, and no callee on the task's path
  (`uart_protocol_*`, `uart_log_bridge.c`, `stack_margin.c`) changed. Same-build high-water spread (1624 fresh vs 1496 B later; used 2480 vs 2544 B idle,
  2608 vs 2608 B mid_firing across the two baselines) is runtime path depth (ESP_LOGW under log-queue pressure), already absorbed by SK-01's 384 B tolerance;
  the static ceiling is `check_all_task_stack_budgets.py`'s `info_uart_bridge` row (2208 B).
- **SK-01/SK-02 baselines captured 2026-10-06 (bench agent, delegated owner step), on `c0fefe16`:** `idle` and `web_ui_open` records committed under `docs/stack_margin_baseline/` (`web_ui_open` is synthetic HTTP polling, not two browser tabs; no firing was run, so no new `mid_firing` record -- the existing `eb83c1ac` one is the only one). Stack suite re-run `20261006T151338Z_stack`: SK-01/02/03 PASS; SK-04 FAIL, DRAM largest free block 8192 B under the 8704 B floor (same 8192 B in `get_heap_status` before the suite; not investigated). See `docs/BENCH_TEST_LOG.md` 2026-10-06.
- **SK-04 sampling 2026-10-06 (bench agent):** 29 samples over 85-7293 s uptime, internal largest free block 9728 B in every row (floor 8704 B), no step at web-page fetches or a login; the 57000 s 8192 B failure is not reproduced and 2 h is too short to refute it. A >16 h run is still needed. See `docs/BENCH_TEST_LOG.md` 2026-10-06.
- **SK-04 instrumented 2026-10-06 (not yet flashed):** `dram_watch` (`App/drivers/common/dram_watch.c`) samples the internal largest free block every 2 s from an esp_timer and keeps the lowest value plus the uptime it was first seen; `/api/status` reports it as `heap_internal_largest_low` (null before the first sample) and `get_heap_status` prints it. The first sample under 8704 B logs a WARN plus a once-per-boot per-region internal heap summary, and the on-demand task creates log largest/free before and after. All logging runs from `telemetry_log_task`, never in the timer callback. No Part B code fix was made: the 2 h sampling stayed flat at 9728 B with no step at page fetches or a login, so no allocation is identified to fix, and a speculative move would only guess. Owed: flash this build, then a >16 h bench run that reads `heap_internal_largest_low` and the `dram_watch` log lines to name what takes the block to 8192 B.
- **M17 relay_type round trip 2026-10-06 (bench agent):** `control_set_relay_type` relay 4 0->4->0 read back, persisted across `sw_reset_esp`, `control_get_zones` identical to the snapshot after restore. Web page rendering was not checked; b45d225b then made the zones page list spare relays (past relay_count) with type selectors (host-checked only, not yet viewed on the board). See `docs/BENCH_TEST_LOG.md` 2026-10-06.
- **Pending bench work:** hardware-verify the login gates, AP-fallback radio timing and the
  LCD's "[AP kept up]" render. `crash_report/clear` latency measured 2026-10-04: under 5.4 s
  round trip on a present-and-acknowledged record with a 872 KB coredump (row L/OTA A3 note).
- [x] Bench-verified 2026-10-06 on `c0fefe16` (static 192.168.1.156, mask 255.255.255.0, gw/dns 192.168.1.1, dns2 8.8.8.8: `/api/status` `time_last_sync_epoch` moved from 1791296637 to 1791299702 after the switch, uptime continuous, reverted to DHCP and reachable at the same address): the static-IP API takes optional `dns`/`dns2` (firmware, NVS, web page, `network_*_ip_config`); PC-side unit tests landed 2026-10-04 (`tools/PcTools/tests/test_network_ip_config.py`, `DnsTest`/`DnsToolTest`: field names `dns`/`dns2` per `wifi_provision_http.c`, omitted never sent, dns2-alone refused, read-back compares dns/dns2; negative-tested by dropping dns2 from the body); the bench DNS check is partly done: 2026-10-05 on `5bbdb714`, static 192.168.1.156 with `dns` = gateway and `dns2` = 8.8.8.8 read back matching, `time_synced:true`, board stayed reachable, reverted to DHCP; NOT shown is a resolver actually in use (the last SNTP sync may predate the static switch), so tick only after a sync is observed after the switch. Attempted 2026-10-04: blocked, nothing changed on the board. The running kilnctrl MCP server is at 410c346c, which predates ff1851ca/a3c7d454, so its `network_set_ip_config` has no `dns`/`dns2` parameters (the firmware at 9310367b has the feature). Fast-forwarding the shared main tree was refused (foreign uncommitted `docs/BENCH_TEST_LOG.md` lines). Owner step: fast-forward the main tree, restart the server, then re-run: static 192.168.1.156 with the DHCP mask and gateway, `dns` = gateway, `dns2` = 8.8.8.8, poll, confirm `sntp_synced` (true under DHCP on 2026-10-04), revert to DHCP.
- [ ] Open (owner, manual): the AP-client `ap_password` check (a SoftAP-associated station seeing
  `ap_password` in `/status`) was SKIPPED for lack of a free Wi-Fi adapter on the bench PC. No
  coded bench case exists and none joins a SoftAP from PcTools today, so this stays a manual
  step until the owner adds an adapter or decides how a case should join.
- [ ] Open: `persisted_count` going nonzero to 0 has never been demonstrated.

---

## Field debug (owner 2026-10-19)

- [ ] FD-01: one-click support bundle (GET /api/diag/bundle, PC `diag_bundle_fetch`). Landed on dev, host-tested only: target build and bench download still to verify; /api/status etc. are PC-merged supplements.
- [ ] FD-02: durable per-firing temperature trace in flash, about 1 sample per minute. Queued.
- [ ] FD-03: reset/crash history ring of 16 boots. In progress.
- [ ] FD-04: SNTP wall-clock timestamps. In progress.
- [ ] FD-05: Pico trip history, last 16 trips, kept on the ESP. Queued.
- [x] Each shipping build's ELF is archived to firmware/KilnFW/elf_archive: flash_firmware at flash, make_release via tools/archive_release_elf.py; diag_bundle unpack matches dump_elf_sha and reports a missing ELF.

## Zone sensor and relay flexibility (owner 2026-11-27)

Plan: `docs/ZONE_SENSOR_RELAY_FLEX_PLAN.md` (Opus plan review 2026-11-27 folded in).

- [x] WP-0: kilnlink protocol 19, `KILNLINK_ZONE_FLAG_SOURCE_SAFETY_TC`, Pico S2 setpoint rule. Landed, host-tested, bench pending.
- [x] A1-A4: a zone may use the Pico's J7 safety thermocouple (virtual channel 3, cal pass-through, J7 entry carries the Pico thermocouple). Landed, host-tested, bench pending. J7 save needs a v19+ peer (INFO-9).
- [x] A5: UI (zones page J7 choice + zone graphic), LCD temperature page, docs (SAFETY_CASE J7 section).
- [x] A6: any thermocouple for any zone, out of order, regardless of zone count; no two zones share a thermocouple (J7 counts); consumers key on the mask channel.
- [x] B1+B5: refuse two zones sharing a relay; zones page labels and K4 note.
- [x] B2: ESP CT sweep derives ownership per relay.
- [x] B3: Pico CT ownership accepts relay ids 0..3. Landed, host-tested, bench pending (ESP sweep derivation is B2).
- [x] B4: per-zone RELAY_ON from the hardware shadow; Pico uses it from v19 peers. Landed, host-tested, bench pending.
- [x] Opus review SaftyFW fixes: J7-flagged entries excluded in every consumer (MED-1), per-zone flag after session apply (LOW-1), S2 J7-only tests, flag mirror static asserts, LINK_PROTOCOL notes. Landed, host-tested.
- [x] Opus review zone/relay fixes (two rounds): load-tolerant overlap with refusal at firing start, readiness, sweep, autotune and aux-convert; relay bound 0..3; CT map plan covers absent zones and the Pico skips the legacy S14 arm on a non-identity map; same-zone relays on one clamp; probe_wanted; wizard relay labels and step 5 overlap check; tests negtested. Landed, host-tested, bench pending.
- [x] CT0..CT2 numbering in sweep messages; overlap and load-conflict messages take a caller buffer (254c99257).
- [x] Opus review 3 (J7) fixes: peer check before zones_cfg_lock (HIGH-1), OTA interlock reads a J7 zone (HIGH-2), backup import peer refusal and merged channel check (MED-1) (9625894a6). Landed, host-tested, bench pending.
- [x] Review-3 LOW/INFO batch: J7 sample peer compatibility, boot loop programs every channel, autotune beyond-count peers absent, MEASURED_VALID freshness, J7 tc_type hidden (3dfcf52df).
- [x] MAX31856 driver hardening ZR-17..58 (Opus review chain): config change discard window, has_good_result clear, cfg_unconfirmed repair by live_check, failed-write protection with the intended value, no-op skip. Host-tested, negtested, bench-installed 2be98f9ec (benchmain37).
- [x] OT-01 (owner 2026-11-28): one thermocouple per zone, at least one zone. Writes refuse mask 0, multi-bit and thermo_count 0; legacy stored masks load but block use. Bench-installed 92cd3d5 (benchmain38).
- [x] settings_source links into a closed slot collapse to Custom on POST, load, blob import, backup import (with a plan warning), export and setters; links >= MAX still refused (92cd3d5a3). Bench-checked (benchmain38).
- [x] SaftyFW configure probe-timeout fix in workbench (build lock held, poisoned CMake state removed) and the stale MSYSTEM test (120bc34af).
- [x] j7ride: J7 loss rides through (protocol 20 conversion counter, Pico liveness proof, ESP ride-through for a J7 zone with a >= 20 peer). Host-tested, bench pending.
- [ ] j7ride: before relying on the feature, on the kiln check that zone byte 13 (the conversion counter) advances in PUSH_CONTEXT (first firing after the update); it needs the DRDY provider (expander ready at boot). PC decoder tools/PcTools kilnlink_capture.py still decodes byte 13 as reserved; update it when convenient.
- [ ] j7ride: the longest-identical-run diagnostic (`safety_core_zone_longest_identical_s`) has no reader: no existing Pico debug or statistics reply can carry it without changing a frame length or the protocol version, so reading it needs a debug probe. An ESP-side diagnostic is not built.
- [ ] j7ride follow-up: after the first real firing read `safety_core_zone_longest_identical_s` per zone and confirm the 60 s window (`CONTEXT_PROVEN_VALUE_WINDOW_S`) against the longest identical run; tighten or loosen with that number.
- [x] j7drop (owner 2026-12-20, a momentary thermocouple drop never faults): host tests pin a J7 loss of 5/20/60/300/1800 s on a 3-zone firing (Pico ready) as never a fault, heat kept, own PID back after 30 s; four drops latch ride-through without a fault; a protocol 19 Pico or no DRDY provider faults as before; Pico tolerates J7 open (fault bit) for 3600 s and recovered 5/20/60 s drops; an SPI failure or NaN on J7 still trips S5 at about 60 s (named limit, KNOWN_ISSUES J7R-02). /api/status gains drdy_provider and j7_ride_ready (Safety page row when a zone uses J7; "not possible" when no other zone has a thermocouple); they do not show the Pico conversion counter advancing. Not pinned: both CPUs in one loop (see KNOWN_ISSUES J7R-02).
- [ ] Open LOW: backup_export "zone" label (cfg_convert reads it).
- [ ] Open LOW: backup dry-run plan has no line for live zones that load normalisation changed in RAM only (deferred).
- [x] Bench, no heat (benchmain37 and benchmain38, HTTP only): one-TC refusals, closed-link collapse, out-of-order mapping, relay remap saves, shared TC/relay 409, K4 refused, J7 refusal texts, TC1/TC2 fresh.
- [ ] Bench, needs Pico protocol 19 over SWD (owner permission): J7 zone accepted, J7 zone 0 reads the Pico, Pico sees it not working with S2 kept. CT re-sweep needs relays, so it waits for the owner.

## Future work — KilnFW PC-link command acknowledgement

**CLOSED**, moved out of this file 2026-08-24, closed in the owning doc
2026-08-24 (`5df2190`, `a458a8f`, `7b4c087` — all verified ancestors of
`origin/main`; `check_bridge_reject_reason.ps1` and
`test_bridge_reject_reply.py` both pass). This section had become a pure
forwarding address with no open row of its own — collapsed here 2026-09-16
so it can't be mistaken for live work. Two deliberate, still-visible gaps
live in the owning doc, not here: `display_bridge_task` awaiting an owner
decision (delete vs. restore), and `BLIT_DATA` staying fire-and-forget by
design. Full detail: [`firmware/KilnFW/TODO.md`](firmware/KilnFW/TODO.md)
section 11.

---

## Decisions taken, so they are not re-litigated

| Decision | Date | Where the reasoning lives |
|---|---|---|
| **The web drop-down is three groups -- Firing, Kiln setup, System -- and every page is nested under exactly one of them.** A group carries no href and never navigates; it is a disclosure only. The former top-level "Safety" group is dissolved into Kiln setup at full depth, because the menu supports exactly one level of nesting. No destination was dropped, and the menu stays a static array -- it is not auth- or state-aware. | 2026-09-18 | `firmware/KilnFW/App/drivers/http/nav.js`, the NAV_LINKS header comment |
| **A zone's time-proportioning window and its minimum on-time are one constraint, not two settings.** `heater_window_ms >= 3 * max(heater_min_on_ms, 10 s)`, enforced at every config door. Below that ratio no fractional duty can be rendered and a PID zone silently becomes a bang-bang one — this bench ran a 2 s window against the 10 s floor and every commanded duty rendered as OFF. | 2026-08-29 | `firmware/KilnFW/docs/PID_CONTROL.md` "The window and the minimum on-time are not independent" |
| Pico bench path is the Debug Probe: SWD plus its UART bridge on GP16/GP17. **The Pico's own USB is not used.** | 2026-08-16 | `firmware/SaftyFW/docs/ARCHITECTURE.md` §1 |
| **On-board relays K1-K4 are for galvanic isolation and switch other relays only — never element current.** They are EE2-12NUH signal relays (2 A, 125 VA max), so element switching was never physically possible. This retires the duty-window contact-life worry; the downstream device's own life and coil inrush now set the limit. | 2026-08-24 | `firmware/KilnFW/TODO.md` §6A.0, `hardware/datasheets/mainBoard_Relay/EE2-12NUH.pdf` p7 |
| ~~**PSRAM stays disabled** on the ESP32-S3~~ — **reversed 2026-08-17: PSRAM is ENABLED** (octal, 8 MB) and used for LVGL draw buffers + heap + several task stacks | 2026-08-16, reversed 2026-08-17 | `firmware/KilnFW/TODO.md` §9.1a |
| Library paths use `${KIPRJMOD}/../lib`, not a KiCad path variable | 2026-08-16 | `docs/REPO_LAYOUT.md` B1 |
| OTA authentication is challenge–response on the AP password, never a form POST | 2026-08-16 | `firmware/CommonFW/docs/UPDATE_PROTOCOL.md` §2 |
| Update frames and the version handshake are a **frozen compatibility floor** | 2026-08-16 | `firmware/CommonFW/docs/LINK_PROTOCOL.md` |
| **A request and its reply may never share a command id.** Telling them apart by payload length structurally blocks a short refusal reply, which is why SAFETY/DISPLAY/TOUCH's driver-error paths stayed silent. `GET_CT_CAL`/`GET_PARAM`/`GET_CONFIG_PAGE` moved to `0x22`/`0x23`/`0x24`; `GET_FW_VERSION` keeps its shared `0x0B` as the documented exception, being inside the frozen floor where a refusal is never needed. | 2026-08-24 | `firmware/CommonFW/docs/LINK_PROTOCOL.md` |
| **The two links version independently.** `UART_PROTOCOL_VERSION` (PC↔ESP) was an alias of `KILNLINK_PROTOCOL_VERSION` (ESP↔Pico) behind a hard-equality gate, so an isolated-link bump refused every PC command until pc_tools moved. Bitten three times before being split. | 2026-08-24 | `firmware/KilnFW/App/drivers/common/uart_task_ids.h` |
| K4 → line-contactor interlock: J10 pin 1 = NO, pin 2 = COM, pin 3 = NC (read from the K4 symbol's rest position, not silkscreen) — still wants a continuity check against the physical part | 2026-08-16 | `firmware/SaftyFW/docs/HARDWARE.md` §3 |
| E-stop circuit is normally-closed by design. ~~No jumper fitted, so an as-built board reads permanent STOP~~ — **corrected 2026-08-24 by measurement**: `pico_gpio_read(9)` reads LOW on this bench, i.e. a contact IS fitted and S7 correctly stays quiet. Do not plan around needing to fit one; measure instead. The stale note also masked a real inversion — `discrete_task.c` had `!gpio_get()` on an active-HIGH pin, so this healthy reading decoded as *pressed*, hidden because S5 latched first and `safety_guards_tick()` early-returns while any trip is latched | 2026-08-16, corrected 2026-08-24 | `firmware/SaftyFW/docs/HARDWARE.md` §5, commit `642dd54` |
| ESP32-S3 boot-loop (repeating stack overflow in the main task, right after LVGL's boot banner) fixed by raising `CONFIG_ESP_MAIN_TASK_STACK_SIZE` 3584→8192 | 2026-08-19 | `firmware/KilnFW/App/main.c`, `sdkconfig.defaults` |
| Internal SRAM exhaustion: `xTaskCreatePinnedToCore()` always takes TCB+stack from internal SRAM, and Wi-Fi/lwIP + LVGL had claimed nearly all of it by the time later tasks tried to start (caused the AUTOTUNE/WIFI UART-task registration failures). Fixed at the source — moved LVGL's allocator and the Wi-Fi/lwIP pools to PSRAM — not by shrinking the tasks that were failing | 2026-08-20 | `firmware/KilnFW/TODO.md` §1 |
| `uart_owner_transfer()` called `xSemaphoreCreateBinary()` (a heap alloc) on every single UART transfer; under real interactive load this exhausted internal SRAM (`ESP_ERR_NO_MEM` bursts every ~40s). Fixed with a static, stack-resident semaphore | 2026-08-18 | `firmware/hwAbstraction/esp/uart/uart_owner.c` |
| LVGL hit-testing cannot escape a parent that doesn't contain the touch point, and a non-`LV_OBJ_FLAG_FLOATING` child of a flex column silently joins the flow and eats the page's content budget | 2026-08-20 | `firmware/KilnFW/App/drivers/ui/ui_topbar.h` |
| benchproto returned a **stale reply from a different command** after every PC reconnect: the host's `msg_index` restarts at 0 per connection while the firmware's dedup ring and per-task ACK cache live for the MCU's boot lifetime. `FAULT_LIST` reported "0 faults" while 8 were armed — a clean-decoding wrong answer, diagnosed by reply *length* (3 bytes is `FAULT_SCHEDULE`'s shape, not an empty list's 2). Fixed with a `SYS_SESSION_RESET` handshake that must itself bypass dedup | 2026-08-23 | `firmware/CommonFW/src/benchproto_link.c` |

---

## How the work gets done — delegate to Sonnet subagents

Standing instruction from the repository owner, 2026-08-21. It applies to every
milestone below and to any new work filed against this roadmap.

**The coordinating session should not implement roadmap work itself.
Implementation is assigned to Sonnet subagents, and the coordinator oversees
them.** In practice that means:

- The coordinator reads enough of the code to write an accurate brief, splits
  the work into non-overlapping file scopes, dispatches Sonnet subagents, and
  then verifies what comes back. It does not sit down and write the feature.
- **Sonnet is the default worker model.** Opus and Haiku are available when a
  task genuinely calls for them; Fable coordinates and reviews only, and is
  never a worker.
- **Scopes must not overlap.** Two agents editing the same file collide
  silently and the loser's work is lost. Every brief names the files it owns
  and the files it must not touch.
- **Builds stay central.** Concurrent `idf.py` runs against one build
  directory clobber each other, so subagents write code and the coordinator
  compiles once. Briefs say "do not build" explicitly.
- **Verification is not delegated.** A subagent's report is a claim, not
  evidence. The coordinator builds, flashes, and exercises the change against
  the four levels in "What 'done' means" below before any item here is ticked.
- The narrow exception is shared scaffolding that encodes a hazard already paid
  for in a debugging session — the kind of thing a fresh agent reliably gets
  wrong. Writing that once, centrally, so every delegated task inherits the fix
  is cheaper than briefing the hazard into every agent.
  `firmware/KilnFW/App/drivers/ui/ui_topbar.h` is the worked example: it exists
  because LVGL hit-testing cannot escape a parent that does not contain the
  touch point, and because a non-`LV_OBJ_FLAG_FLOATING` child of a flex column
  silently joins the flow and eats the page's content budget. Both cost a
  session before they were understood.

---

## Working from the repository root

Claude and the editor are opened at `kilnCtl/` from 2026-08-16 onward. This is
now a load-bearing assumption rather than a preference:

- **Open `kilnCtl.code-workspace`, not the folder.** The ESP-IDF extension needs
  a `CMakeLists.txt` in the workspace folder it is pointed at, and the repository
  root does not have one. The multi-root workspace gives it `firmware/KilnFW`
  while keeping the root open alongside.
- `.mcp.json` uses root-relative paths, including `-C firmware/KilnFW` for the
  ESP-IDF server.
- `idf.py` needs `-C firmware/KilnFW`; `uv` needs `--project tools/PcTools`.

What it changes, and what still needs doing, is
[`docs/REPO_LAYOUT.md`](docs/REPO_LAYOUT.md) "Working from the repository root".

---

## Cross-processor invariants

Any change that touches these needs both plans read, not one:

- The safety processor **never blocks on the link**. A frozen ESP core must not
  be able to stall it.
- The safety processor is **RX-only while firing**; the telemetry relaxation
  applies outside firing and to unacknowledged broadcast frames.
- **The safety processor must be alive to start or continue any heater-on event.**
- Current measurement is **load-active detection and a power estimate only**.
- Guards clear two independent bars — a magnitude correct operation cannot reach,
  and a duration a transient cannot sustain.
- All board relays are **pilot relays**, driving external contactors and SSRs.
- **Neither processor is updatable while the kiln can heat**, and the Pico
  enforces that itself rather than trusting the ESP.
- **Each processor checks the other's protocol version**, in both directions, and
  neither trusts the other's data until both agree. The frames that establish
  that, and the ones that carry an update, are frozen so a mismatch can never
  lock out the fix.

## What "done" means

Same four levels everywhere, and they are not interchangeable:

**planned** → **built** (compiles, `-Wall -Wextra -Werror`) → **host-tested**
(synthetic inputs, negative paths) → **hardware-verified** (observed on the real
board). [`firmware/KilnFW/docs/PROJECT_STATUS.md`](firmware/KilnFW/docs/PROJECT_STATUS.md) keeps
built and verified distinct; every plan here is expected to do the same.

## Roadmap upkeep

Standing rules, not a to-do list — apply them every time this file changes,
they never get "checked off":

- Milestone ticks mirrored into the owning plan, not only here
- `Last reviewed` date bumped whenever a milestone changes state
- New work filed under a milestone, or a new milestone added with its owner
- **A finished item leaves this plan.** Either it moves to a
  reference/doc file (a decision, hazard, or reasoning someone will re-hit
  — a one-line pointer here is enough) or it is deleted. Ticked boxes and
  completion narratives do not accumulate here; a milestone that is fully
  done collapses to one line
