# Setup wizard (`/setup`)

One page, `firmware/KilnFW/App/drivers/http/setup_wizard_page.html`, served as static HTML. It has no routes of its own beyond
the progress record (`GET/POST /api/setup/progress`). Every value it shows is read from the board, and every save goes
through the route the matching settings page already uses. Nothing here stores a copy of a board value.

The reader is a potter who has never programmed: each sentence says what to do, where to find the answer, and what to do
when they do not know. Temperatures and rates are shown and typed in the user's unit (stored in C). Durations of 60 minutes
or more are written as "13 h 24 min".

## 1. Steps and their order

Step ids never move. `WIZARD_ORDER` is the one list of the shown order, and the number on screen is the position in it.
`SETUP_WIZARD_LAYOUT` (7) is the layout of the progress record and is mirrored in `setup_wizard_progress.h` and
`cases_web_safety.py` (`_WIZ_STEP_COUNT`, `_WIZ_LAYOUT`, `_WIZ_ORDER`; a drift check guards it).

| Shown | Id | Title | What a save writes | Readiness item(s) that decide it |
|---|---|---|---|---|
| 1 | 0 | Before you start | nothing; "I have seen it" posts `/api/crash_report/ack` | none |
| 2 | 1 | Wi-Fi, time zone and temperature unit | `/api/settings/tz`, `/api/unit_pref` | `network` |
| 3 | 2 | Zones and thermocouples | zones config (names, thermocouple input, heater or on/off device, kiln size) | `thermo_count` |
| 4 | 3 | Thermocouple type and check | zones config (type, calibration offset, tube answer), then reads the chip back | `calibration` |
| 5 | 4 | On/off devices (vent, fan) | zones config (hysteresis, minimum on/off) | `control_mode` |
| 6 | 5 | Relays | zones config (relay mask, relay type, names, most relays on at once) | `relays_assigned` |
| 7 | 6 | Temperature limits | zones config (highest, fastest heating, lowest); the board raises the safety ceiling to the highest zone maximum | `guard_max_temp`, `guard_cross_zone` |
| 8 | 7 | Safety processor and current sensors | safety commissioning params (thermocouple type, offset, tube, supply, power, rate guard, current sensors), the current sensor setup and its check | `safety_commissioned`, `ct_attribution` |
| 9 | 11 | Emergency stop test | `POST /api/estop/verify` | `estop_verified` |
| 10 | 8 | Let the kiln learn how it heats (autotune) | a link to the autotune on `/settings/zones`; PID numbers typed by hand go to `POST /api/zones/pid` | `autotune` |
| 11 | 10 | Login (optional) | `/api/auth/security` (password, then policy) | none |
| 12 | 9 | Final check | nothing | `profile_saved`, `storage` |

Each step can be opened directly (`/setup#step=6`), and each one re-reads the board on entry. Writes are per step: a wizard
left at step 6 leaves steps 1 to 5 really applied. The ceiling is set in the limits step only; the safety step shows it
as text (a hidden value keeps what is checked and posted).

Buttons: "Continue where you left off" opens the first step not done, in the shown order. "Next" on a step goes to the next
shown step (the last step has only "Back to the list"). Leaving a step with typed values asks first ("Leave without saving"; Cancel
keeps them). The time zone box is a list of about 25 zones with an "Other" rule box; the browser's zone is preselected only
when nothing is stored, a stored rule that is not in the list shows as Other with the rule kept, and saving untouched sends
the stored rule back. Names like `Europe/Paris` are refused with a message. The tube question in step 4 has three answers
(bare wires 0, normal tube 60, thick-walled tube 90); any other stored value lives under Advanced and is kept when untouched.

## 2. How "done" is decided (`computeStepState`)

- A step is **Done** only when the user saved it (stored state `done`) and `/api/readiness` agrees.
- Readiness ok without a save is state `check`: the pill says **Already set, please check**, or **Not answered yet** on a
  blank kiln (nothing saved in any step: a value there can only be a factory default). The word is said once, never repeated in
  the detail line. The step's own "Yes, this is right" or Save button records it.
- Stored done while readiness says not done or cannot yet is **Needs another look** (regressed) with the readiness sentence.
- Skipped stays skipped; skipping a safety-relevant step (limits, safety processor) blocks completion.
- The emergency stop test (id 11) is decided by readiness alone (`estop_verified`); a save there only posts the verify.
- Readiness unreachable is **Not checked**, never done and never complete.
- The final check (id 9) has no answer of its own: it is Done when nothing else is missing, else To do.
- "Your kiln is ready" is not shown while the thermocouple type step (id 3) is in state `check`; that step is named and linked
  in "Still to do". Display only, no start refusal.
- The final gate says "Your kiln is ready" only when no readiness item that blocks a start is open and no safety-relevant step
  is skipped. Runtime notices (a tripped safety processor, a crash report) are shown apart from the setup list, never as a
  setup step.

Words shown for each readiness item come from `PLAIN_ITEMS` in the page (step, link, one plain sentence). Board texts the
wizard shows may be reworded; texts other tools match on are kept. The Readiness page (`/readiness`) shows two lists from
`blocks_start`: "Must be done before a firing" and "Good to have"; a green item has no "Fix this" link.

## 3. The emergency stop step

The step polls `/api/status` every 2 s. `estop_pressed` is `true`, `false` or `null` (no answer from the safety processor),
and the line reads "Emergency stop: pressed / not pressed / no answer from the safety processor". There is no option to turn
the emergency stop off (owner rule 2027-01-01): a kiln with no button runs only with a wire across the two emergency stop
terminals (J1 on the controller board), and fitting that wire is the user's acceptance. There are two separate choices, and Save needs exactly one
(both ticked is refused). "I have a button. I pressed it and this page showed it." opens only when this page visit itself saw
the line read "pressed". Inside the fold-out, "I have no emergency stop button. I fitted the wire, and I accept that the kiln
runs without an emergency stop." opens from the board's own flag (`estop_seen` on `/api/status`, kept over a power cycle) with
the input reading "not pressed" now. An old "seen" without a press this visit says "The controller saw the circuit open earlier.
If you have a button, press it now." The step note records which choice was used. On an already verified kiln the step shows the
confirmation and the live line only (no tick box, no Save), and a lost confirmation reply is recovered by re-reading readiness.
There is no reason box. Save posts `/api/estop/verify`, which answers 409 with a plain sentence
unless the board has seen the input pressed, the link is up and the input now reads not pressed; a successful confirmation
uses the seen record up, and a confirmation on an already verified board answers ok and writes nothing. It also answers 409
("update the safety processor first") while the safety processor still reports the retired polarity 1 for 0x0212, and the
`estop_verified` readiness item reads not done with the same text. The start refusal is unchanged. A fold-out "My kiln has no emergency stop button" says: there is no
setting that switches the emergency stop off; without a button the controller reads "pressed" and will not heat; to run
without one, join the two terminals with a wire and accept that the kiln runs with no emergency stop and must be switched
off at the breaker; steps: see "pressed" with no wire fitted, breaker off, fit the wire, breaker on (sign in again if asked), see "not pressed", if the
Safety page still shows a stop clear it there, tick and save; if the wire was already there, take it out first (breaker off) so the page sees
"pressed" once; always breaker off before opening the cabinet.

What the step can show: on an idle kiln the main contactor (K4) is already open, so its opening cannot be observed, and a
press latches a safety trip even when idle (`safety_guards.c`, S7, checked first). `estop_pressed` is the debounced live input
(`discrete_task_estop_pressed` into `LINK_FLAG_ESTOP`), so "not pressed" returns after release while the trip stays latched.
The step therefore asks, in order: make sure no firing runs; press; see "pressed"; release; see "not pressed"; clear the stop
on the Safety page ("Clear latched trip"; until then no start is accepted). A note says this tests the emergency stop input and its wire to the controller; whether it also cuts the power can only be
tested while the kiln heats: press it once early in the first empty firing, listen for the main contactor, then clear the stop.
Press in a firing: S7 trips, the relay opens, the trip stays latched until cleared on the Safety page.

## 4. Where progress lives

1. The record is the `cfg` LittleFS file `setup_wiz.bin` (old NVS blob kept as a read fallback, migrated at first boot; see
   `docs/CONFIG_FILESYSTEM.md`). A save while cfg is unmounted is refused and the format prompt applies.
2. It is deliberately thin: `{version, per step {state pending|done|skipped, ts, note}}`. It holds no configuration value.
3. `/api/readiness` is authoritative over the record (section 2).
4. A save for a layout the page does not know is refused with 409 (a stale tab cannot mark the wrong step).

## 5. Safety rules the page keeps

- Heat only on an explicit action: the current sensor check says "This heats the kiln", needs the "I am at the kiln" tick, and
  has a Stop button. Closing the page does not stop it.
- The autotune start on `/settings/zones` always asks first: several hours, kiln empty except shelves and posts, lid closed,
  someone nearby. Cancel starts nothing.
- A safety processor that did not answer, or whose values were not read since the link came up, blocks every save in step 8
  ("Nothing was saved").
- A confirm box lists the old and new value of every critical change; Cancel has the focus.
- A double click saves once (`lockSave`).
- Step 5 (on/off devices) reopens when step 3 newly makes a zone an on/off device.
- Hand-entered PID numbers count as done just like an autotune result.

## 6. Current sensor setup (clamp-meter flow, step 8)

Step 8 asks whether current sensors (CTs) are fitted (`ct_installed`) and how they are wired (one per zone, or one for the
whole kiln; derived from the committed `zone_ct_channel`, `0x031F` only while that group is unset). The wiring question
and the sensor table appear only after "Yes". The setup is offered once `ct_installed = 1` is committed and the settings
above match what is committed. Flow (`/api/safety/commissioning/ct_guided_cal`, `mode:"commission"`, widget `kcCtCommission`
in `commissioning_shared.js`, engine `ct_commission_engine.c`):

1. Zero all CTs with every relay off (4 s).
2. One step per relay: clamp the meter on the wire leaving that contactor, press Heat (10 s settle, 2 s sample, then off).
3. After the heat the page asks for the clamp-meter reading; the step cannot finish without it.
4. The CT with the highest mV rise is attributed to that relay (rise at least 20 mV, every other CT under 0.5 x the winner);
   otherwise no CT or ambiguous (Retry or Skip).
5. The review lists old and new mapping, gain, zero; it blocks the write when readings disagree by more than 10 %, a zone
   has no CT, or one CT heard two zones. Confirm writes `zone_ct_channel`, `k_ct`, zero and a rescaled `i_normal` in one
   staged commit read back from the Pico. Only zones 0 to 2 are written.
6. Zones whose CT moved lose their `i_normal`; "Check which sensor reads which zone" must be run again for them.

Bounds: 15 s poll dead-man, grant loss, temperature ceiling and a 60 s energized cap while a relay is on; 120 s poll dead-man
with relays off; place 300 s, amps, result and review 120 s each; 30 min backstop; three invalid samples abort a heat. Cancel
is always available except while settling or committing. The run token is kept per tab in `sessionStorage`; Refresh adopts it
and leaving the step during a run asks to cancel. If the Pico rejects the values, nothing is changed; if it acked but the
read-back failed, the page says to re-read; if an unstage fails, the ESP latches every other config write until the Pico
reboots or a CT setup commit succeeds. Do not duplicate any bound or rejection text.

Words on the screen: each screen says, in short plain sentences, what the user does now, what the kiln does now (which heater is on, for about 12 s), what to read on the clamp meter (amps, around ONE single wire, not the whole cable) and what comes next. The danger note (do not open the electrical box if you are not used to working in it; ask an electrician) stays on the first screen and on the no-sensor-found screen. Raw terms (CT channel numbers, mV, A_fs, zero, board states, the firmware's own reason and warning texts, the live sensor table, the old and new values of the review) sit in a closed "Technical details" part of the widget. A board text that reaches the user as a refusal is shown as a plain sentence followed by the firmware's reason; in every other case only the plain sentence is shown and the board text is in the details. The safety page does not mount this widget; it only links to it from the manual Advanced commissioning.

## 7. How to test it

- Page logic: `node firmware/KilnFW/App/test/test_setup_wizard.js` (the real page script in a vm) and the other page tests that
  load the page (`test_tc_type_units.js`, `test_kiln_size.js`, `test_host_refusal_pages.js`, ...).
- `tools/check_wizard_drive.ps1` (about 1 minute once the host program is built): builds `test_wizdrive_host.c` (real zones,
  readiness, settings, safety commissioning and PID handlers, loopback only; `/__pressed?v=0|1|n` sets what `/api/status`
  says about the emergency stop, `/__seen?v=0|1` the board's own "seen pressed" flag) and runs the node drives (`drive_blank`, `drive_wizard`, `drive_configured`, `drive_totp`)
  and, when Edge is installed, the browser walks: `walk_blank` (one zone F, three zones F, on/off zone C, blank to "Setup
  complete"), `walk_configured` (every Save untouched leaves the stored configuration identical; an interrupted walk resumes
  in order) and `walk_comfort` (Next through every step, leaving with unsaved values, time zone untouched and changed, the
  emergency stop pressed seen / never seen / no answer, and a scan that no screen in C or F shows a raw key, enum word, flag
  name or the other unit).
- `test_time_sync.c` reads the time zone list out of the page and checks every rule with `time_sync_tz_is_valid`.
- PcTools: `test_bench_test_cases_web_safety.py` mirrors the step state rule for the bench.
- Screens: `tools/ui_preview` serves the page with example data (never on a kiln).
