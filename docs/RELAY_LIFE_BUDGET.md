# Relay type and contact-life budget

Shipped 2026-09-06. Each relay gets a **type** — `ssr | contactor | mercury`
— that sets a rated contact-life budget; firmware tracks cycles and shows
budget used, indication only (firing and every other operation stay
allowed at any budget level).

## Behaviour

- **Heater relays** (K1/K2/K3/K5): type is chosen per zone, in the zones
  page (`relay_type`, `ZONES_CFG_VERSION` 19→20, default 0 = `ssr`). Since
  `relay_mask` lets a zone drive several relays, the type applies to each
  relay in the mask; the cycle counter stays per relay.
- **Safety relay** (K4): type is chosen in the safety commissioning page,
  stored in the ESP's safety settings store, default `contactor`, and the
  select **does not offer `ssr`**.
- **Thresholds**: above 80% of rated life, a persistent WARNING icon shows
  on the LCD home topbar and the web dashboard; above 90%, ERROR. `ssr` has
  no budget (icon never shown, percent reported as null).
- **Rated-life table** (`relay_cycles.h`): `contactor` = 100,000 cycles,
  `mercury` = 1,000,000, editable per relay via an optional
  `rated_override` (0 = use the table). No datasheet for a specific
  contactor or mercury-wetted relay is in this tree — these are
  industry-typical defaults, not measured facts.
- **Reset**: a per-relay cycle-count reset requiring confirmation, **web
  diagnostics page only** (`kcConfirm()`). The LCD's own two-tap Reset
  control was removed 2026-09-19 (UI_PLAN.md section 6.4); the Relay Life
  page is read-only. Reset writes through the flash worker and logs an
  INFO event with the old count.

## K4 counting

K4 is driven by the Pico (`relay_owner.c`); no Pico-side counter and no new
link field were added — `firmware/SaftyFW/docs/RELAY_WEAR_ANALYSIS.md`'s
decision against a Pico counter stands. Instead the **ESP** counts K4 edges
by observing K4's state on every safety-status frame it already receives: a
fifth slot in `relay_cycles` (`RELAY_CYCLES_SAFETY_INDEX`), incremented on
an observed off→on or on→off transition, guarded against the Pico's
`boot_id` changing (a reboot loses the ESP's last-observed state, so a
spurious edge right after boot is not counted). This misses transitions
that happen while the ESP itself is rebooting — accepted, since the
indication only needs to track roughly ~10 transitions per firing against a
100,000-cycle budget. Shipped in `c6d41fc` (K4 edge counting in
`safety_link_frames.c` + the safety relay type in `safety_cfg_store`);
review fixes in `09769f5` and `81f2f34`.

## Persistence

`persist/relay_cycles.c/.h` counts lifetime transitions for all five
relays (four ESP heater relays + K4), versioned blob `relay_cyc` (NVS key
≤ 15 chars) in `kiln_nvs`, blob version 1→2 (adds the fifth slot),
persisted at most every 600 s in a firing or autotune (2 h idle, on change only) and flushed at firing stop / autotune end,
written only from the flash worker (never a re-entrant dispatch). Budget
percent and tier (`none|warn|error`) are computed on read from the stored
cycle count and rated life, never stored themselves.

The dashboard JSON carries `relay_life: [{type, cycles, uses, rated, percent,
tier}]` (5 entries) and `relay_life_tier` (the max tier over all budgeted
relays).

## Counting and showing (RELAYREC, 2026-12)

- **One recorder.** Wear is counted where the known relay state changes: `kiln_io_note_relay_shadow_changed()` in `owners/kiln_io.c`,
  under the io lock, after the hardware write. Per relay it adds one to a change counter (a closing and an opening each count) and
  stamps the off time. It cannot fail, waits for nothing, and a relay OFF is never slower or gated by it. A refused ON, a failed write
  that left the relay as it was, and a repeated command change nothing, so they record nothing; a write that failed but moved the relay
  is recorded from the re-read. Every source is counted alike: manual (web, LCD, PC), firing zones, profile relay steps, spare outputs,
  the autotune relay phase, current sweep, guided calibration, all-offs, chip repair and expander resets. The unlocked emergency OFF
  records nothing; the next locked one does.
- **Fetch, not add.** `relay_cycles` takes the counters under its own wear lock (never with the io lock held) at each read, save,
  reset and restore (reset and restore first, so waiting changes are neither lost nor added to the fresh value). Nobody calls
  `relay_cycles_add()` any more outside `relay_cycles.c`; `tools/check_relay_writes_through_owner.ps1` enforces that.
- **Saving.** Idle: only on change, at most every 2 h (owner rule). In a firing: every 10 min. During an autotune: every 10 min as well,
  and once when the run ends. The write happens on the executor task outside its lock; the autotune and relay owner tasks never write
  flash. Planned restarts save first, as before.
- **Shown versus stored.** One closing plus one opening is one use, the way the rating is given. The stored count (and a backup) is the
  number of changes; only the display halves it, in one function, `relay_cycles_display_count()`. `relay_cycles_budget()` returns
  `cycles` (stored) and `uses` (shown); percent, the 80 % and 90 % warnings, the LCD Relay Life page and the web diagnostics table follow
  `uses`. `/api/status` `relay_life[].cycles` stays the stored count (backups read it); `uses` is new. Wear missed before this change
  cannot be reconstructed and is not.

## Not yet verified on hardware

LCD icon/page rendering, K4 edge count against a real Pico.
