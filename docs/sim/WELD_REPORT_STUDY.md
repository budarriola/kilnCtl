# WELD-REPORT: a heater relay stuck on is looked for at a start and at a firing end

Built 2026-12-29, host-simulated, not kiln-verified. Code: `profile_executor_weld.h` (pure decision), `profile_executor.c` (`weld_exec_tick`, `exec_weld_arm_start`, `exec_weld_refuse`, `exec_weld_end_tick`), `profile_executor_relay_io.c` (relay hold in `apply_relay`, K4 kept in `release_profile_relay_claim`).

## What existed

- Guard 3 with a usable own sensor needs the zone commanded off for 30 s (`GUARD3_CT_WAIT_S`), then current at or over `max(i_present, 1.5 A)` for 60 s: a verdict after about 90 s of a heat-off window. Without a sensor it needs a temperature rise while the heat is off (minutes to hours, G3WELD-NOCT). Guard 4 reads the absolute 1.5 A floor only.
- At the end of a firing (`exec_enter_terminal_state(DONE)`, `release_profile_relay_claim()`) the zone relays are forced off and K4 is released in the same tick. Nothing looks at the zones' sensors after that; the next start did not look either.
- At a start `profile_executor_run()` commits RUNNING, then asks for K4 (`heat_enable_acquire_since`) after dropping the lock. The control loop switched zone relays on from its first tick, with no wait for K4 (`apply_relay` only gates on fault sources). K4's own state reaches the executor through the watchdog task's 2 s timer `k4_closed_s` (used by the G12 no-current notice).
- The Pico's S3 (load active, no heat commanded, `stuck_on_time_s` 20 s default) is blind at a start because heat is commanded within a second; S9 only follows a trip.

## What it does

Start (`run`, power-loss resume, autotune start, resume after a pause): armed only when an active zone has its own sensor (installed, calibrated, unshared; a stale link counts as a sensor without evidence). `apply_relay` holds every zone relay off. K4 known closed for 2 s, then one 1 Hz look per zone: two readings under 1.5 A clear a zone; a reading at or over 1.5 A that stays steady (not falling: under 0.7 x peak less 0.5 A restarts the stretch) for 10 s with 8 samples is stuck on. Stuck: FAULTED, relays off, K4 given back, text `<zone>: relay stuck on. Breaker off, replace relay. Not started`. Limits: window 12 s from K4 settled, 20 s from arming; then the start goes on unchecked.

End (DONE only: normal end and finished short): K4 is kept; the same look with a first-look clear (one reading under the floor opens K4 at once), at most 12 s, then K4 opens. A stuck zone sets the notice. A Stop, a pause, a fault and an emergency stop open K4 at once. The hold itself ends on the next tick, without a verdict, on a Pico trip, any fault source, a lost link, a zone relay whose OFF write failed or that is on, or another heat owner (`weld_end_must_open`); its 12 s are real time, and the watchdog task gives K4 back after 15 s, or at once on a stale control tick (`exec_weld_end_backstop`).

Notice: `weld_notice_mask` in `s_exec` (PSRAM, no stored key), status `weld_mask`, JSON key `weld` (only when non-zero), web run card line, LCD notice strip (`ui_page_home_weld_text`, name cut to 8) and, while the cooling banner replaces that strip (a firing ends hot, so for hours), the banner's first words "Heater relay stuck.", event `FIRING_WELD` (12, ERROR, note `weld z2`). A zone's notice stays until a start check that looked at that zone and found nothing, or until a start uses the zone without a sensor; a firing that does not use the zone leaves it. After a pause the fault text ends in `Not resumed`.

## Words (web and LCD)

`<zone>: relay stuck on. Breaker off, replace relay` (the web adds a full stop).

## Decisions and costs

- The floor is the guard 3 and 4 absolute 1.5 A (`GUARD3_CT_MIN_ABS_A` is now defined as `WELD_FLOOR_A`); no stored normal current, no `i_present`, no ratio.
- A start with sensors waits about 6 s (K4 timer 2 s, two readings); a stuck relay is found about 14 s after K4 closes; the whole check never exceeds 20 s.
- Delaying K4 at a DONE end by up to 12 s lets a stuck relay heat for that time. Not delayed: Stop, fault, emergency stop.
- The end look also stops, and K4 opens, when the safety processor restarts, and before a software reset, a factory reset or any update claim (upload, rollback, recovery boot). A restart loses the notice (RAM only).
- While the start check holds the relays the pulse is held too (the load-cap denial rule), so the first pulse after it is never shorter than the 10 s minimum on-time.
- A notice for a zone whose sensor can no longer look, or that no longer has a heater relay in the kiln, is dropped at the next start.
- `profile_exec_status_t` grew by the weld byte (1784 to 1792 B); the pin in `test_profiles_http.c` is updated.
- The status field replaces nothing. A shared bit in `ct_none_mask` would have printed a stuck relay as a "no current" zone on the existing page and in the E-stop text.
