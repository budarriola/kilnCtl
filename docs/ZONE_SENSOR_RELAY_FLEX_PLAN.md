# Zone sensor and relay flexibility plan

Owner decision 2026-11-27:
- **A.** A zone may use the Pico's own J7 thermocouple (the safety thermocouple) as its measured temperature.
- **B.** Any relay may drive any zone. The exception is K4, the safety relay, which stays fixed.

This mirrors the AT work (`ad3913ba5`..`645029b6a`), where the Pico counts every zone thermocouple. The owner accepted that a J7 zone shares one sensor between its control and the safety check. The UI and the docs must say so.

The plan was revised after the Opus plan review of 2026-11-27. References are at `origin/dev` on that date. Paths are under `firmware/KilnFW/App/drivers/` unless named otherwise.

## Facts

- **Relays.**
  - `KILN_IO_RELAY_COUNT` is 4.
  - The logical relay to contactor mapping follows the miswire remap in `owners/kiln_io.h:1-65` (for example, logical relay 2 drives K5/J11 and relay 4 drives K1/J3). UI labels must use that table, not the schematic order.
  - K4 is driven only by the RP2040, so no `relay_mask` can reach it. The `relay_valid_bits` check is at `zones_config_json.c:341,346`.
  - Feature B needs a pin test and UI text for K4, not new exclusion logic.
- **The zones page already allows any relay combination** (`zones_page.html:1270-1279`).
  - Zone-versus-aux overlap is refused already (`zones_config_json.c:230`).
  - Zone-versus-zone overlap is not checked.
- **The identity assumptions** that feature B removes:
  - the ESP CT sweep (`zones_current_sweep_task.c:121,441-456,491,609,1895-1898`);
  - Pico CT ownership: `relay_id < 3` at `SaftyFW safety_core.c:1307-1313` and the `ct_channel_map` max in `config_params.c` (`zone_ct_channel` stays 0..2, it is a CT channel index);
  - Pico per-zone relay state: `relay_now_mask & (1u<<z)` at `safety_core.c:1316-1328`.
  - Relay 4 (bit 3) is already in `relay_now_mask` on the wire.
  - S14/S15 are CT-current checks. They use no temperature.
- **A zone's temperature today** is `thermo_combine(..., MAX31856_CHANNEL_COUNT=3, thermo_mask)`, then cal, then sheath tau. That pattern runs at:
  - `profile_executor.c:925-960`
  - `profile_executor_run.c:159-186`
  - `autotune_engine.c:184-204,636,663,759`
  - `autotune_engine_step_identify.c:290-294,357-365,715,1028`
  - `zones_current_sweep_engine.c:905-911`
  - `thermo_channel_read.c:21-38` (`thermo_zone_raw_from_readings`), which the context push uses.
  
  Zone count is tied to `thermo_count`: see `zones_config_json.c:341,344` and the aux union at `:230,:739`.
- **J7 on the ESP.** The reading arrives in Frame A as `TC_TEMP_C` plus the `TEMP_VALID`/`TC_NOT_INSTALLED`/`TC_INJECTED` flags.
  - It is cached in `safety_link.h:920-1010` as `tc_temp_c` (NaN when invalid) and `age_ms`. The cache is polled every 500 ms.
  - The Pico already enforces its own snapshot age before setting `temp_valid` (`SaftyFW link_task.c:860-970`).
  - `is_borrowed` is always false, so the value is always the Pico's own J7.
- **Pico use of context zone entries.** These consumers read the entries:
  - `context_reduce_zones` for the S2 setpoint and the S10 nearest zone (`snapshots.h:207`);
  - `zone_working`, `over_any` (S1), `stalled_any` (S13) and `tcrange[]` (SR-33) (`snapshots.h:459-600`);
  - the S8z/S11z inputs (`safety_core.c:1388-1405`, `safety_guards.c:270-390,1185`).
  
  S2 needs `zone_count > 0` (`safety_guards.c:1423`). The PN-04 repeated-fault trip is CJ only (`safety_guards.c:1172`).

## Design

### WP-0. Protocol 19 (CommonFW, SaftyFW)

- Bump `KILNLINK_PROTOCOL_VERSION` from 18 to 19, additively. `KILNLINK_MIN_COMPATIBLE` stays at 7.
- Gate both sides on `peer_version_known && peer_protocol_version >= 19`. Follow the TEST_TRIP precedent at `safety_link_frames.c:337,341,1258`.
- Add `KILNLINK_ZONE_FLAG_SOURCE_SAFETY_TC` to `kilnlink_context.h:59-62`, with its mirror in `SaftyFW snapshots.h:126-129`, and a mirror test.
- Add one new Pico rule. A zone entry that is ACTIVE and flagged SOURCE_SAFETY_TC counts toward `max_zone_setpoint_c` (S2) only. It never counts toward working zones, the S10 nearest zone, over, stalled or tcrange. This way a J7-only kiln keeps S2.
- Record v19 in LINK_PROTOCOL.md, and also document the RELAY_ON meaning change from WP-B4.

### A. J7 as a zone sensor (KilnFW, PcTools)

- **A1. Encoding.** `THERMO_MASK_SAFETY_TC = 1u << 3`.
  - **OT-01 (owner 2026-11-28): one zone, one thermocouple.** Every active zone's mask has exactly one bit among 0..3 (1, 2, 4, 8); writes refuse 0 and multi-bit masks, a stored legacy mask loads but blocks firing, autotune and readiness. The averaging wording below is superseded.
  - A zone's mask is either ESP channels only (bits 0..2) or exactly `THERMO_MASK_SAFETY_TC`. Averaging J7 with ESP channels is refused, because it would hide J7 inside the average and weaken S10.
  - At most one zone may use J7.
  - Bit 3 is an explicit allowance. It does not widen `thermo_count`.
  - Every validator and converter accepts bit 3:
    - zones POST;
    - `zones_config_json.c`;
    - accessors;
    - `zones_config_migrate.c`;
    - `zones_config_convert.c`;
    - `kiln_cfg_store.c`;
    - backup import and export (`backup_import.c:1594-1632,2706`, `backup_export.c:446,528`);
    - PcTools (`zones_http_client.py`, `mcp_server_control.py`).
- **A2. Virtual channel 3.** Add a J7 slot to `ThermoChannelSnapshot`.
  - `thermo_channels_read` fills it from `safety_link_get_status` before it takes any lock.
  - Every combine site then calls `thermo_combine` with count 4. No per-site helper is needed.
  - The J7 sample is valid only when all of these hold:
    - the link is up;
    - the peer protocol is 19 or later;
    - `TEMP_VALID` is set;
    - `TC_NOT_INSTALLED` and `TC_INJECTED` are clear;
    - the value is finite;
    - `age_ms` is at most `MAX31856_CONTROL_MAX_AGE_MS` (3000).
  - Otherwise the sample is a sensor fault, handled like a faulted MAX31856 channel (guard 7, and the pause and trip paths).
  - Fix the identity fills that assume zone equals channel (`autotune_engine.c:184-186`, `autotune_engine_step_identify.c:290-294,357-365`).
- **A3. Type and calibration.**
  - The J7 zone's tc_type is `zones_config_get_safety_tc_type()`. The zones page shows it read-only.
  - `zones_config_apply_cal` passes a J7 zone through unchanged. `zones_config_json_validate` rejects a nonzero `cal_offset_c` on a J7 zone.
  - The cal pages refuse a J7 zone and point to the Pico calibration.
  - Sheath tau still applies.
- **A4. Context push** (`safety_link_frames.c:597-667`).
  - A J7 zone's entry is sent with:
    - MEASURED_VALID clear;
    - measured_c NaN;
    - tc_fault 0;
    - TCRANGE clear;
    - sample_counter frozen;
    - ACTIVE, setpoint and RELAY_ON as for any other zone;
    - SOURCE_SAFETY_TC set.
  - A Pico of any version therefore sees a not-working zone: no double count, no ride-through on the echo, and no over, stalled or SR-33 flag. A v19 Pico also keeps the S2 setpoint.
  - Fix the existing bug where the builder takes `tc_type`/`tc_fault`/`sample_counter` from channel i rather than from the zone's mask (`:621-645`). That fix applies to ESP-channel zones.
  - A1 and A4 land together. No build may accept a J7 mask without this push and the v19 gate.
- **A5. UI and docs.**
  - **Zones page:** a "Safety thermocouple (J7)" choice, exclusive with the channel boxes, with the warning that this zone's control and the safety check share one sensor. When the peer is older than v19, show "safety processor needs an update".
  - **Pages that rebuild masks or list channels:**
    - `setup_wizard_page.html:642,2069,2102,2182`, which drops bit 3 today;
    - `main_page.html:549-601`;
    - `safety_config_page.html:172`;
    - `zones_http_get.c:446`;
    - `dashboard_http.c:244-253`;
    - `readiness_http.c:431-436`;
    - `uart_bridge_ext_control.c:62-65`;
    - `zone_aux_convert_core.h:42`.
  - **LCD:** zone labels show "J7" where a channel is shown (`ui_page_temperature.c:233`, `ui_page_home_refresh.c:570,1135`, `ui_page_diagnostics.c:1148`).
  - **Docs:** ZONES / CONFIG_REFERENCE, and a SAFETY_MODEL note on the J7 zone entry.
- **A6. Any thermocouple for any zone** (owner addition).
  - `thermo_mask` may name any hardware channel (bits 0..2) or exactly J7 (bit 3) for any zone, in any order, whatever `thermo_count` (the zone count) is. Valid bits no longer derive from `thermo_count`.
  - New rule in the config validator and backup import: no two zones share a thermocouple (J7 counts as channel 3), message `TC<N> is assigned to zone A and zone B`. The setters stay order-independent; the whole-config validate is the gate.
  - tc_type is per channel, applied (at boot and again live after every zones commit: POST /api/zones, backup restore, kiln-config import/swap, aux restore, LCD tc_type) to the channel a zone's mask names (a channel no zone names keeps Type K and raises nothing). Autotune peer and cold-junction reads, the LCD temperature page and home rail, and the OTA interlock snapshot read through the mask, not zone index.
  - Not done here (link agent, `safety_link_frames.c`): the context frame still keys `tc_type` and `tc_fault` on channel `i == zone index`.

### B. Any relay for any zone

- **B1. Overlap (KilnFW, PcTools).** Refuse two zones that share a relay bit, with the message "relay N is assigned to zone X and zone Y". Add the check in the same validators as A1.
- **B2. ESP CT sweep.** Derive CT ownership per relay:
  1. Energize each assigned relay on its own, through the existing sweep claim.
  2. Find the CT channel that rises.
  3. Commit `ct_channel_map[ch] = relay index` (0..3).
  
  The identity map stays only as the seed for an unswept board.
- **B3. Pico CT ownership (SaftyFW).**
  - Accept relay ids 0..3. This lifts `relay_id < 3` at `safety_core.c:1307-1313`, and the `ct_channel_map` max in `config_params.c:57-59,475-477` (it holds a relay id, so it goes to 3). `zone_ct_channel` (0x0320-0x0322, `config_params.c:144-146,598-600`, `config_store.c`) is a CT channel index and stays 0..2.
  - The ESP caps at `KILN_IO_RELAY_COUNT - 1`.
- **B4. Per-zone relay state (KilnFW, SaftyFW; needs WP-0).**
  - **ESP:** per-zone RELAY_ON becomes `(safety_pico_relay_mask(shadow) & zone.relay_mask) != 0`. That is the hardware shadow through the single choke point, not the executor's intent, so autotune, the sweep, danger mode and manual writes are all covered.
  - **Pico:** use the flag only from a v19 peer. Otherwise keep `relay_now_mask & (1u<<z)` for zones 0..2. With no valid context, behave as today.
- **B5. UI.**
  - The zones page relay boxes use the remap labels and add the note "K4 safety relay is fixed and not listed".
  - The overlap error is shown inline.
  - After any `relay_mask` change, prompt a CT re-sweep.

## Work packages

Each package lands with targeted host tests and negtests (`tools/negtest.ps1`).

| WP | Scope | Firmware | Depends on |
|---|---|---|---|
| 0 | v19, zone flag and mirror, Pico S2 setpoint rule | CommonFW, SaftyFW | none |
| A1-A4 | mask bit, validators, virtual channel 3, cal policy, context push | KilnFW, PcTools | 0 |
| A5 | UI, LCD, docs | KilnFW, docs | A1-A4 |
| B1+B5 | zone overlap validator, zones page labels, note and error | KilnFW, PcTools | none |
| B2 | ESP per-relay CT sweep | KilnFW | B3 |
| B3 | Pico CT ownership relay ids 0..3 | SaftyFW | none |
| B4 | shadow-derived RELAY_ON, Pico v19-gated use | KilnFW, SaftyFW | 0 |

**Bench check, no heat.** Set zone 0 to J7 on the bench board (its zone 0 TC is open), then check that:
- the zone reads the Pico value;
- the Pico reports the zone as not working, with S2 still active;
- a relay remap plus a CT sweep commits the new map.

This needs both ESP and Pico on v19. Heat runs only when the owner asks.
