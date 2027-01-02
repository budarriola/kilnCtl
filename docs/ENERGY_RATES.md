# Electricity rate schedule (ROADMAP row COST, package r1)

Status: built, host-tested, not kiln-verified (2026-12-24). This package is the record, its store, `GET/POST /api/rates`
and backup coverage. The editor page (r2, `/settings/rates`, `rates_page.html`; the matching rule is `kcRatePriceAt(schedule, date)` in `app.js`) is built; the energy buckets (e1/e2) and the dashboard cost card (d1) are separate
packages. The firing cost itself is computed in the browser, from this schedule and the energy buckets, in the
browser's local time; the firmware only stores and serves the schedule and never uses it for control.

Code: `persist/energy_rates.{h,c}` (pure rules), `persist/energy_rates_cfg.{h,c}` (store), `http/energy_rates_http.{h,c}`
(routes), backup in `http/backup_export.c` (`backup_export_energy_rates`) and `http/backup_import.c`
(`backup_import_energy_rates`). Tests: `test_energy_rates.c`, `test_energy_rates_http.c`, `test_backup_import.c`
(energy_rates section), `test_http_auth_enforce.c` (tiers).

Energy input note (PICOPWR, 2026-12-24): the energy a firing records comes from the Pico's `energy_wh` counter when it is trusted. An un-updated Pico under-reads a cycling heater by roughly 6 to 38 percent depending on load (about 13 percent over the owner's 7 h run), host-modelled from the kiln log and not kiln-verified. After a Pico update it is within about 2 % in host tests with kiln-like noise; not kiln-verified. See `docs/KNOWN_ISSUES.md` PICOPWR.

## The record (version 1)

| field | rule |
|---|---|
| `currency` | 1 to 3 visible characters, UTF-8 (Basic Multilingual Plane only), no control characters, no blank. Default `$` |
| `note` | 0 to 40 characters of free text, no control characters. Default empty |
| `default_price` | price per kWh in steps of 0.0001 currency ($0.4372 is 4372), 0 to 60000. 0 means "not set": no cost is shown when it is the price that applies |
| `entries` | 0 to 24 of the objects below |

Entry: `months` (12-bit mask, bit 0 = January ... bit 11 = December, non-zero), `days` (7-bit mask, bit 0 = Monday ...
bit 6 = Sunday, non-zero), `start_min` (0 to 1439, inclusive), `end_min` (1 to 1440, exclusive, and greater than
`start_min`: an entry never wraps midnight, enter an evening-to-morning band as two entries), `price` (1 to 60000).

An empty schedule (no entries, default 0, `$`, empty note) is valid and is the factory state.

### Matching rule (the browser implements the same rule; `energy_rates_price_at()` pins it)

For a given local month (1 to 12), weekday (0 = Monday ... 6 = Sunday) and minute of day (0 to 1439), the FIRST entry in
list order whose month bit, day bit and `[start_min, end_min)` window all match wins; if none matches, `default_price`
applies. Overlaps are allowed (list order resolves them). Holidays are not modelled in version 1 and cannot be entered: the schedule holds months and weekdays, never dates. Arguments out of range
answer `default_price`.

JavaScript equivalent: `for (e of entries) if ((e.months >> (month-1) & 1) && (e.days >> weekday & 1) && minute >= e.start_min && minute < e.end_min) return e.price; return default_price;`
(JavaScript `Date.getDay()` is 0 = Sunday: use `(getDay() + 6) % 7`, and `getMonth() + 1`.)

## API

### `GET /api/rates` (tier OPEN)

Cost is monitoring information shown to logged-out viewers and the schedule holds no secret. Response (JSON):

```
{"v":1,"currency":"$","note":"SDG&E TOU-DR1","default_price":4372,
 "entries":[{"months":4095,"days":127,"start_min":960,"end_min":1260,"price":6150}, ...],
 "max_entries":24,"price_unit":0.0001}
```

`currency` and `note` are escaped: `"`, `\`, `<`, `>`, `&`, `'` and every non-ASCII character become backslash escapes
(`\uXXXX`), so the body is plain ASCII and is safe to put in a page. Worst case (24 entries, every digit and escape at
maximum width) is 2112 bytes (measured by `test_energy_rates`; a 24-entry GET with ordinary text is 1855); the response buffer (PSRAM scratch) is 2560 bytes and the formatter returns an error
rather than truncate.

### `POST /api/rates` (tier ADMIN)

Replaces the whole schedule. Body: urlencoded form, **at most 2048 bytes** (Content-Length above that is refused 400
before any byte is read; the worst case, 24 entries with a 40-character three-byte note, is about 1.3 KB):

```
currency=%24&note=SDG%26E+TOU&default_price=4372&n=2&e0=4095%2C127%2C960%2C1260%2C6150&e1=4095%2C127%2C0%2C960%2C3000
```

`e<i>` is `months,days,start_min,end_min,price` for `i` in `0..n-1`; fields after `n` entries are ignored; unknown fields
are ignored. All fields except the `e<i>` beyond `n` are required (`note` may be empty). Numbers are plain digits.

Results: `200 {"ok":true}`; `400` with a plain-text message naming the first bad field and entry index
(`entries[3].end_min must be 1 to 1440 and greater than start_min`), nothing saved; `400` for a missing, oversized or
truncated body; `503` when the cfg partition is unmounted; `409` while a backup restore is running or when the stored file is
unreadable or was rejected at boot (see Storage); `500` when the flash write itself failed (nothing changed). Validation is all-or-nothing and the write is one atomic cfg file write; the live schedule is
replaced only after the file is written.

During a firing or autotune: allowed (no 409). Editing rates does not affect control, and `POST /api/settings/tz`,
the nearest neighbour, is not gated either. (Contrast `POST /api/aux_outputs`, which is mode-gated because it changes
relays.)

## Storage

One cfg-LittleFS file, `energy_rates.dat`: `<4-byte rev><379-byte record>`; the record is version 1, little-endian, with
a CRC-32 over the first 375 bytes. cfg only (no NVS copy). A missing file is the empty schedule (price 0) and the first
save creates it. A present but rejected file (wrong size, wrong version, CRC failure, otherwise invalid) or one that
cannot be read (an I/O error, or no memory for the boot-time read) is handled exactly like the other cfg-only stores
(`pref_cfg_fs_resolve_nvs_retired`): the empty schedule stands for the boot (so `price_at()` answers the default
price 0 and neither boot nor a firing is blocked), a rejected file is copied to `energy_rates.dat.bad`, the file is not
overwritten, the store is listed degraded in `GET /api/cfgfs`, and `POST /api/rates` answers 409 (store unreadable).
Recovery is the neighbours' way: `POST /api/cfgfs/discard_rejected?store=energy_rates.dat` (admin) removes the
rejected file (the `.bad` copy stays), after which saves work again at once (no restart: the discard clears the rejected state, the next save writes rev 1). If
instead the boot-time read had no memory (the file is good, no `.bad` copy, the store is not listed as rejected in
`GET /api/cfgfs`), saves are refused the same way but discard would delete a valid schedule: restart the controller.
`POST /api/rates` gives the same 409 for both cases; the `/api/cfgfs` listing tells them apart. No other
store is touched. The in-RAM copy is in PSRAM (the DRAM budgets are full).

Factory reset: the file is in `kiln_scope_cfg_files.c`'s list, so scope kiln and scope all delete it, exactly like
`tz.dat` (the reset reboots, so the RAM copy needs no separate clearing). `POST /api/cfgfs/file` validates it with the
same decoder.

## Backup

`GET /api/backup` carries the schedule under the top-level key `energy_rates` (the same object `GET /api/rates` serves;
the import reads `v`, `currency`, `note`, `default_price` and `entries` and ignores the rest). No `BACKUP_FORMAT_VERSION`
bump: like `unit`, `tz`, `ramp_assist` the key is optional on import.

Import behaviour (same handling as the other operator preferences):

- Key absent (every older backup): the stored schedule is **kept**.
- Key present and valid: the stored schedule is replaced (an explicit empty schedule clears it). The dry run lists the
  restore in its plan.
- Key present and invalid (wrong type, `v` not 1, any field out of range, more than 24 entries): pass 1 refuses the
  **whole** restore with a message starting `energy_rates:` and nothing is written (the same behaviour as an invalid
  `tz`, `unit` or `display_power`).
- Key valid but the write fails at commit time: reported as a partial write ("the rate schedule could not be persisted
  -- the rest of the restore already landed"), as for the other preferences. Profiles are committed last, so none are
  written.

`tools/PcTools` `cfg_convert.py` carries `energy_rates` verbatim (additive top-level key).

## Editor page (package r2)

`GET /settings/rates` (ADMIN page shell like the other settings pages; the schedule itself stays open at `GET /api/rates`). Form fields mirror the record above; prices are typed as decimal currency per kWh (at most 4 decimals, more is refused, never rounded) and converted with `price_unit`. An end time of 00:00 or 24:00 means the end of the day (1440). The "what applies now" line uses `kcRatePriceAt` with the browser's local time. The page has an import/export text box (the GET shape); no real tariff is built into the firmware.

## Dashboard cost card (COST d1)

A "Firing cost" card on the dashboard (`main_page.html`, shown logged out). Arithmetic: `kcRunCost` and `kcRunCostText` in `app.js` (block `KCCOST`), tests `test_run_cost_ui.js` and `test_run_cost_dom_ui.js`. No firmware change.

- Running: "So far: 3.1 kWh, $0.93 (33 min)". Cost is each 15 minute bucket's energy priced by the schedule, a bucket that straddles a rate change split by time (a bucket whose interval is empty, as on the tick that crosses a 15 minute boundary, counts as one second). With a remaining-time estimate a second line follows: "Estimated total: about $1.83 (rough)".
- Ended: "Last run: 15.2 kWh, $7.01, ended 2 h ago (ran 6 h 5 min)". None: "No firing recorded since the controller started."
- Source line: "From the current sensors." / "Estimated from heater on-time and rated power." / "Partly from the current sensors, partly estimated." When the kiln's zone differs from the browser's: "Prices use the kiln's time zone."
- `measured_below_nameplate` adds one note ("The current sensors read well below the rated power of the elements."), hidden while the run is under 15 minutes.
- Element power per zone: the zone's own stored power when it has one; a zone without one gets an equal share of the whole-kiln power divided by the heating zones only. An on/off zone (vent, fan) without a power of its own counts nothing, is not part of that division, and does not make the estimate unavailable; with a power of its own it counts with it.
- `nameplate_missing`: energy only (no money, no estimate, no link) and the note "Element power is not set, so energy cannot be estimated." A run with 0 Wh shows "So far: 0.0 kWh (1 h)" with no cost; the estimated total is left out when the recent average power is 0. A null or malformed entry in the rate answer counts as no schedule.
- No schedule readable, or a price of 0 ("not set") where the run's hours fall, or a run needing more than 20000 minute steps: energy only plus a link "Set electricity rates" (`/settings/rates`); never $0.00. Before the first `/api/run_energy` answer the card is empty; a failed one shows "Cost not available." The schedule's `currency` is the symbol; no fixed daily charge and no baseline credit (the schema has neither).
- Polling: the dashboard's 2 s status poll hands its `/api/status` and `/api/profile_exec` answers to the card; `/api/run_energy` is fetched at most every 30 s, `/api/rates` once per page load (again, at most every 30 s, after a failure). The pricing is recomputed only when the run answer, the schedule, the zone or the remaining time (to the minute) changes.
- Clock: the kiln's (`time_now_epoch` plus the local time since the answer) when `/api/status` says `time_synced`, else the browser's.
- Time zone: the device's `time_tz` (a fixed offset, or `Mm.w.d[/h[:mm[:ss]]]` DST rules (minutes honoured, seconds ignored; the string is trimmed); other forms fall back to the browser zone) except exactly `UTC0`, the factory default, which counts as not set and uses the browser zone. The device-zone path steps whole minutes (`kcCostSegments`, `kcTzWall`).
- The estimate: remaining time times the average power of the last two complete buckets (the run average with fewer), priced at the future clock times. It assumes recent power continues, so it reads low early in a firing and high in a hold. The remaining time comes from `/api/profile_exec` (profile firings and the all-zones autotune dwell phase, also for a logged-out viewer) or the admin autotune estimate; the relay phase and a single-zone autotune have no open remaining time, so there the card shows no estimate (a firmware field would be needed). A failed `/api/profile_exec` poll keeps the last good answer for 3 polls. The bill is the authority.

## Example: SDG&E TOU-DR1

Source: SDG&E "Schedule TOU-DR1 Total Rates Table", effective 2026-08-01
(`https://www.sdge.com/sites/default/files/regulatory/8-1-26%20Schedule%20TOU-DR1%20Total%20Rates%20Table.pdf`), total rate in dollars per kWh,
rounded to 4 decimals: summer on-peak 0.6914, off-peak 0.4642, super off-peak 0.3743; winter on-peak 0.6147, off-peak 0.5306, super off-peak 0.4372.

Read before using:

- These are the prices **without** the baseline adjustment credit (0.10702 $/kWh on use up to 130 % of the baseline allowance, both seasons). A kiln firing
  is extra use and is likely billed above the allowance. If your use stays inside it, subtract 0.1070 from every price.
- The base services charge (0.79343 $/day) is not a per-kWh price and is not included.
- Tariffs change several times a year and the bill is the authority: check the prices against your bill before relying on any cost shown.
- Holidays are not modelled: the schedule holds months and weekdays, never dates, so a holiday is priced as the weekday it falls on.

Structure (summer = June to October, winter = November to May; first match wins, so the order matters): on-peak 4 PM to 9 PM every day; super off-peak
midnight to 6 AM on weekdays and midnight to 2 PM on weekends, plus 10 AM to 2 PM on weekdays in March and April; off-peak at every other time. Summer and
winter prices differ, so each band is two rows. Paste the JSON into the page's import box, press "Load into form", check "what applies now", and Save.

| row | band | months | days | time | price |
|---|---|---|---|---|---|
| 1 | on-peak, summer | Jun-Oct (992) | all (127) | 4 PM-9 PM | 0.6914 |
| 2 | on-peak, winter | Nov-May (3103) | all | 4 PM-9 PM | 0.6147 |
| 3 | super off-peak, summer weekdays | 992 | Mon-Fri (31) | midnight-6 AM | 0.3743 |
| 4 | super off-peak, winter weekdays | 3103 | 31 | midnight-6 AM | 0.4372 |
| 5 | super off-peak, summer weekends | 992 | Sat-Sun (96) | midnight-2 PM | 0.3743 |
| 6 | super off-peak, winter weekends | 3103 | 96 | midnight-2 PM | 0.4372 |
| 7 | super off-peak, March and April weekdays | Mar-Apr (12) | 31 | 10 AM-2 PM | 0.4372 |
| 8 | off-peak, summer | 992 | all | whole day | 0.4642 |
| 9 | off-peak, winter | 3103 | all | whole day | 0.5306 |

```
{"v":1,"currency":"$","note":"SDG&E TOU-DR1 2026-08","default_price":0,"entries":[
 {"months":992,"days":127,"start_min":960,"end_min":1260,"price":6914},
 {"months":3103,"days":127,"start_min":960,"end_min":1260,"price":6147},
 {"months":992,"days":31,"start_min":0,"end_min":360,"price":3743},
 {"months":3103,"days":31,"start_min":0,"end_min":360,"price":4372},
 {"months":992,"days":96,"start_min":0,"end_min":840,"price":3743},
 {"months":3103,"days":96,"start_min":0,"end_min":840,"price":4372},
 {"months":12,"days":31,"start_min":600,"end_min":840,"price":4372},
 {"months":992,"days":127,"start_min":0,"end_min":1440,"price":4642},
 {"months":3103,"days":127,"start_min":0,"end_min":1440,"price":5306}]}
```

Rows 1 and 2 come first so on-peak wins over the all-day off-peak rows 8 and 9; rows 3 to 7 come before 8 and 9 for the same reason. The default price stays 0
because rows 8 and 9 cover every minute.

## Energy buckets (`GET /api/run_energy`, COST e2)

Read only, OPEN tier (monitoring information, no secret, nothing it can change). The energy of the current or last run
(a profile firing or an autotune session), in 15 minute buckets, from `persist/run_energy.c`. Nothing is kept across a
reboot: after boot the state is `none`.

```
{"v":1,"state":"ended","source":"measured","flags":0,"measured_low":false,"measured_high":false,
 "measured_below_nameplate":false,"measured_untrusted":false,"nameplate_missing":false,"rebased":false,"overflow_48h":false,
 "bucket_saturated":false,"bucket_s":900,"elapsed_s":3600,"ended_ago_s":120,"total_wh":8123,
 "overflow_wh":0,"measured_s":3600,"estimated_s":0,"buckets":[2000,2100,2023,2000]}
```

- `state`: `none` (no run since boot, everything 0, `buckets` empty), `running`, or `ended` (the figures are frozen until the next run starts).
- `source`: `none` (state none); `estimated` (no second of the run was measured); `measured` (the nameplate estimate covered at most 5 percent of the accounted seconds and `measured_low` is clear); otherwise `mixed`. `measured_s` and `estimated_s` (seconds of each kind) are in the response so the page can show the measured share.
- `bucket_s` 900; `buckets` holds Wh per bucket, oldest first, only the buckets in use (at most 192 = 48 h). Energy after 48 h is in `total_wh` and `overflow_wh` only.
- `elapsed_s`: run time so far (running) or the whole run (ended). `ended_ago_s`: seconds since the run ended, 0 while running; it is as of the last one-second tick, so it can be about a second old.
- Wall time of bucket i (the browser's own clock, so the device needs no clock or time zone): `now - (ended_ago_s + elapsed_s - i * bucket_s)`. Bucket 0 is always the run start and the index is run time / 900 s; buckets never move or shift, and `rebased` concerns the Pico counter only.
- Pricing rule for the dashboard card: a bucket covers `[start, start + bucket_s)`, and the last one may be shorter (up to the run end). Power is assumed even inside a bucket. When a rate change falls inside a bucket, split the bucket's energy in proportion to the time on each side and price each part at its own rate. Rate boundaries are minute-grained. Example: a bucket from 3:53 PM to 4:08 PM holds 900 Wh and the rate changes at 4:00 PM. 7 of its 15 minutes are before the change and 8 after, so 420 Wh are priced at the 3:53 PM rate and 480 Wh at the 4:00 PM rate.
- Time zone: the rates are local-time (clock times of day, months, weekdays). The card should use the device's time zone when one is configured (`time_tz`, a POSIX TZ string, in `GET /api/status`) and the browser's time zone otherwise, so a viewer in another time zone still sees the kiln's prices.

Flags (`flags` is the raw bit set; each named one is also a boolean):

- `measured_low` (0x10): the current sensors read almost nothing while the heaters were on, so the estimate was used. Check the current sensors or the kiln power setting.
- `measured_high` (0x20): measured energy was well above the kiln power setting at least once (information only). Check the kiln power setting.
- `measured_untrusted` (0x40): the Pico counter was valid but current sensing is not calibrated on every heating zone, so the estimate was used.
- `nameplate_missing` (0x01): an estimated second had a heating zone with no nameplate watts, so that zone counted 0.
- `measured_below_nameplate` (0x80): information only; changes no number and no mode, the measured value is still used. The measured energy is less than 70 % of what the element ratings predict, compared over the run so far (it clears again above 75 %; it needs a known nameplate and 20 Wh of estimate). A current sensor may be unplugged, or the ratings entered may be too high. Elements also lose power as they age.
- `overflow_48h` (0x02): the run passed 48 h; `overflow_wh` is the energy after the 48 h the buckets cover and belongs to the time from start + 48 h to the end. `bucket_saturated` (0x04): a bucket reached 65535 Wh (65535 Wh in 15 minutes is 262 kW, so it cannot happen on a real kiln). `rebased` (0x08): the Pico counter restarted or jumped during the run and was re-baselined.

Memory: the handler takes one PSRAM block per request (scratch 768 B + snapshot 420 B + response buffer 2048 B, freed before it returns; no stack arrays). The worst-case body (192 buckets of 65535, every field at its widest) is 1560 bytes; the formatter returns an error (the route answers 500) instead of truncating. run_energy gained two 4-byte fields in its PSRAM state for the end time (no `.dram0.data`, no `.dram0.bss`).
