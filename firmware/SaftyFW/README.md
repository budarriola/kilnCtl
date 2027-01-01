# SaftyFW — kiln safety processor firmware

> **Status:** early implementation, first real-hardware boot succeeded, isolated link now proven end to end · **Last reviewed:** 2026-08-23
> **Keep this file current.** It is the entry point; if the document set or the
> headline facts change, update it in the same commit.

FreeRTOS firmware for the **Raspberry Pi Pico (RP2040)**, designator **A1** on
the kilnCtl main board, running in the isolated `GND_Safty` domain.

**2026-08-18: first flash to a real Pico.** Immediately double-faulted at
boot (`~DRDY` GPIO IRQ armed pre-`vTaskStartScheduler()` called FreeRTOS
ISR-safe APIs before the SMP port's cross-core scheduler state existed --
diagnosed via GDB against OpenOCD's gdbserver, fixed in
`src/tasks/thermo_task.c` by arming the IRQ from inside the task body
instead of from `main()`). After the fix, confirmed via GDB that the idle
task runs normally (thread mode, no exception). No CT transformers or
thermocouple ICs attached yet, so `current_task`/`thermo_task`'s real sensor
paths are still unverified against real hardware -- only scheduler bring-up
and the boot sequence itself are hardware-confirmed so far.

The pico-sdk + FreeRTOS-Kernel (SMP) CMake project, the boot sequence, the
task/priority/core-affinity shells and the isolation CI grep check exist under
`src/` and compile clean under the real arm-none-eabi-gcc/pico-sdk toolchain —
see `TODO.md` for what's built vs. still pending. This directory also
still holds the design documents below, written before implementation so the
thresholds, the wire protocol and the failure analysis could be argued about
while they were still cheap to change.

## What it does

The main controller (ESP32-S3, [`../KilnFW`](../KilnFW)) runs the kiln — PID,
profiles, ramps, web UI, its own seven-guard thermal-protection suite. It is
sophisticated, network-connected, and is where bugs live.

**This processor exists on the assumption that the main controller is wrong.**
It watches, independently:

- a thermocouple — its **own** on J7, or one **borrowed** from the main board,
  or both cross-checking each other,
- **three current-sense channels** fed by external current transformers,
- an **E-stop** input,
- the main controller's **setpoints, measured temperatures and relay
  commands**, received over an isolated link,

and when something has gone badly wrong it **de-energizes K4**, which opens an
upstream mechanical line contactor and removes power from the elements — then
**checks that the current actually stopped**, and escalates loudly if it did not.

It does not control the kiln. It does not improve the firing. It notices, and
it cuts power.

Thirteen guards, of which two only ever warn and three escalate from warning to
trip.
There is deliberately **no over-current guard** — the current channels detect
*load active* and estimate power; fuses and breakers own over-current. The full
set, with thresholds and the argument for each, is in [`docs/SAFETY_MODEL.md`](docs/SAFETY_MODEL.md) §4.

## Three design commitments

**It must not cry wolf.** A safety system that trips spuriously gets bypassed —
reliably, by a reasonable person, eleven hours into a twelve-hour firing, with a
jumper. Every trip must clear two independent bars: a magnitude correct
operation cannot reach, *and* a duration a transient cannot sustain. Most
findings are warnings, not trips. See [`docs/SAFETY_MODEL.md`](docs/SAFETY_MODEL.md) §2.

**A frozen main processor must never hang it.** Nothing on the Pico ever waits
for the ESP: no ACKs, no retries, no blocking transmits. The safety core does
not include the link header; the link task cannot touch the relay; and the two
run on different RP2040 cores. The Pico still transmits — it must, so the main
board can prove it is alive — but it transmits the way a beacon does, not the
way a conversation does. See [`../CommonFW/docs/LINK_PROTOCOL.md`](../CommonFW/docs/LINK_PROTOCOL.md) §2.

**And the main board will not heat without it.** The ESP requests the safety
processor's build identity at boot, receives temperature and current telemetry
every 500 ms, and refuses every heater-on event if that stream stops for more
than 1.5 s — aborting a running firing after 30 s. An unpopulated, unprogrammed
or crashed safety processor means a kiln that will not fire
([`../CommonFW/docs/LINK_PROTOCOL.md`](../CommonFW/docs/LINK_PROTOCOL.md) §8).

## Documents

| Doc | Covers |
|---|---|
| [`docs/HARDWARE.md`](docs/HARDWARE.md) | The traced board: Pico pin map, K4 and the contactor interlock, E-stop and `mainFault` polarity, ADC reference, the back-fed 3V3 rail — **and a correction to `KilnFW`'s isolated-link direction** |
| [`docs/SAFETY_MODEL.md`](docs/SAFETY_MODEL.md) | The nuisance-trip doctrine, the thermocouple-placement modes, all twelve guards with thresholds and rationale, trip semantics, and an honest list of what this does **not** protect against |
| [`../../tools/PcTools/TODO.md`](../../tools/PcTools/TODO.md) | The GUI/MCP server for **both** processors: the move out of `firmware/KilnFW/`, the three transports, and the capabilities that make it usable headlessly |
| [`../CommonFW/README.md`](../CommonFW/README.md) | **The shared link code** — what is shared, what is not, and the rules that let one source build under ESP-IDF, pico-sdk and MSVC |
| [`../CommonFW/docs/LINK_PROTOCOL.md`](../CommonFW/docs/LINK_PROTOCOL.md) | The wire, both ends: framing, the unacknowledged broadcast frame, the ESP→Pico context format, the telemetry frames, **what the web GUI should show**, and the `KilnFW` changes required |
| [`docs/CURRENT_SENSE.md`](docs/CURRENT_SENSE.md) | The analog front end (precision rectifier + 1 s peak hold), why there is no RMS sampler, calibration, and the commissioning check |
| [`docs/THERMOCOUPLE.md`](docs/THERMOCOUPLE.md) | The MAX31856 here vs on the main board, **why type K may be the wrong choice above ~1150 °C**, register configuration, the accuracy budget, and which failure modes read *low* |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Toolchain, one-task-per-interface layering, priorities and core affinity, boot order, **RP2040 flash/watchdog/ADC gotchas**, state machine and trip codes |
| [`docs/CONFIG_REFERENCE.md`](docs/CONFIG_REFERENCE.md) | Every tunable in one table with defaults, and whether getting it wrong is dangerous, a nuisance, or cosmetic |
| [`docs/GUARD_TEST_MATRIX.md`](docs/GUARD_TEST_MATRIX.md) | How each guard is provoked on host and hardware — **nuisance-rejection tests first** |
| [`docs/BOOTLOADER.md`](docs/BOOTLOADER.md) | **The RP2040 has no UART bootloader in mask ROM**, so field updates need one written: flash layout, metadata, recovery mode, and the rollback bar an image has to clear |
| [`../CommonFW/docs/UPDATE_PROTOCOL.md`](../CommonFW/docs/UPDATE_PROTOCOL.md) | Updating **both** processors: the interlocks, the one-password authentication, ESP OTA partitioning, and the frames that carry an image over the isolated link |
| [`TODO.md`](TODO.md) | Sequenced build plan, phases 0–10, including the `KilnFW`-side blockers |

## Wiring the E-stop

**What it is for.** The E-stop must remove power from the elements *by itself*,
with no software in the loop. The safety processor's job is not to perform the
stop — it is to **know that the stop happened**, report it, and take a second,
independent swing at it in case the wiring is wrong.

**Use a double-pole switch, normally closed on both poles.**

| Pole | Wire it to | What it does |
|---|---|---|
| 1 | **In series with the large safety relay's coil circuit** — the external line contactor coil, the same circuit K4's contact (J10 pins 1 + 2) sits in | Opening the switch breaks the coil circuit and the contactor drops out by physics. **This is the interlock.** No logic, no firmware, no processor involved. |
| 2 | **J1** (2-pin), as a normally-closed contact to `GND_Safty` | Tells the safety processor that power was cut. **This is telemetry, not the interlock.** |

Both poles are normally closed: pressing the button opens both at once.

```
                         E-stop (double pole, NC)
                        ┌──────────┬──────────┐
  contactor coil ───────┤ pole 1   │  pole 2  ├─── J1 ── GPIO9 (1k pull-up)
        │               └──────────┴──────────┘         │
        └── K4 contact (J10 1+2) ──────────────┘        └── GND_Safty
```

Pole 2's polarity is not optional. GPIO9 has a 1 k pull-up, so a
**normally-closed contact to ground** is the only fail-safe sense: a pressed
button, a cut cable and a pulled connector all read HIGH, and all read as
*stop*. Do not invert this in firmware — that turns the one honestly fail-safe
signal on the board into a fail-danger one (`docs/HARDWARE.md` §5).

**There is no option to turn the emergency stop off** (owner rule 2027-01-01): a kiln
without a button runs only with a wire across the two J1 terminals, and fitting that
wire is the owner's acceptance that it runs with no emergency stop and must be
switched off at the breaker. Without the button or the wire the controller reads
"pressed" and will not heat.

**What the firmware does in response.** `discrete_task` debounces GPIO9 for
50 ms, then guard **S7** trips immediately — no further conditions, the fastest
guard in the set. On that trip `safety_core` commands `relay_owner` to
de-energize K4 and latch `TRIPPED`, so **the firmware also drops the relay**
rather than merely reporting. On correctly wired hardware pole 1 has already
opened the coil circuit and this command changes nothing; it exists for the case
where the hardware is wrong. The command is retried every 100 ms tick until it
actually lands (a full command queue must never be a silent one-shot), the trip
latch makes it idempotent under a button held for hours, and none of it needs
the link to the main controller — an E-stop is exactly when that link may also
be gone. `firmware/SaftyFW/test/test_estop_deenergizes_relay.c` pins all of it.

**Polarity is fixed.** Param `0x0212` `estop_active_level` still exists in the
tables (ids are permanent) but accepts only `0` and reads back `0`: GPIO9 HIGH is
*pressed*, always. The old "active low" setting (2026-09-08) is gone: it could not
detect a broken line and it was an off switch. A board wired the other way round
reads "pressed" and will not heat. Details in [`docs/HARDWARE.md`](docs/HARDWARE.md)
section 5.2.

**What is covered, and what is not.** Pole 1 alone covers a dead, crashed or
unprogrammed safety processor. The firmware command alone covers a
single-pole switch, a broken pole-1 contact, or coil power arriving from
somewhere it should not. Neither covers a **welded line contactor** — nothing
on this board can (§3 of `docs/HARDWARE.md`); guard S3 will report it and the
current will keep flowing. Nor does anything cover pole 2 being wired but pole
1 not: the firmware would trip and command K4 open, but a welded K4 contact
would then be the only thing between you and a live element, which is why the
series contact — not the firmware — is the interlock.

## Bench verification procedure

Run this **once**, after wiring, before the first real firing, and again
after any rewiring of the E-stop circuit. **No heat is needed or wanted** —
the board can sit cold on the bench the whole time. It tests each pole
independently, because they are independent circuits and either one can be
wrong while the other reads perfectly healthy.

**This fixture, 2026-09-10: pole 1 is permanently unwired, by owner
decision** (`docs/HARDWARE.md` §5.1 "Decision, 2026-09-10"). Step 2's pole 1
check below cannot pass here and is not expected to — skip it, and confirm
`estop_verified` on pole 2 alone: the pole-2 read/debounce/trip/relay-command
chain is what "checked and acted on" means for this fixture, and it is what
`test_estop_deenergizes_relay.c` proves. Do not fabricate a pole 1 result to
satisfy step 2's wording. A future rewiring of this fixture to add pole 1
would restore the full procedure below unchanged.

**No emergency stop button on this kiln?** The wire across the two J1 terminals
takes the button's place, and fitting it is your acceptance that the kiln runs with
no emergency stop (switch it off at the breaker). The controller must see the input
pressed once, so: with no wire fitted, see "pressed"; breaker off; fit the wire;
breaker on; see "not pressed"; clear the stop on the Safety page; then do step 4. If
the wire is already fitted, take it out first (breaker off) so the input reads
pressed once. Always breaker off before opening the cabinet. There is no setting
that switches the emergency stop off.

1. **Power up normally**, E-stop **not** pressed. Confirm the board is idle
   and no guard is tripped (`/safety` or `GET /api/status`).
2. **Press and hold the E-stop.**
   - **Pole 1 (the interlock):** watch or listen to the external line
     contactor. *Correct result:* it audibly/visibly drops out — the same
     click it makes on any normal de-energize. *Failure:* the contactor
     stays engaged, or you cannot tell either way (no visibility into the
     contactor) — stop here and fix the wiring before going further; nothing
     downstream of this pole can be verified by any other step.
   - **Pole 2 (telemetry):** on the same button press, confirm the processor
     saw it — `GET /api/status` (or the diagnostics/safety page) should show
     guard **S7** TRIPPED within about a second. *Correct result:* S7 latches
     TRIPPED. *Failure:* S7 stays clear while the button is held — GPIO9/R10/
     C3/J1 or the button's pole-2 contact is wrong; fix it and re-test before
     proceeding, since an unseen E-stop means the board cannot even report or
     retry the software-side relay drop.
3. **Release the E-stop** and confirm S7 clears (or stays latched if your
   commissioning has it require a manual reset — check whichever behavior
   your commissioning page shows as expected) and the contactor re-engages
   when a heating command is next issued.
4. **Record the result.** If both poles behaved correctly, mark the
   interlock verified: `POST /api/estop/verify` on the main board (or the
   equivalent control on the `/safety` page). The board takes it only after it has
   itself seen the input pressed (step 2) and now reads not pressed; otherwise it
   answers 409 with the reason. This clears the
   `estop_verified` item on `/readiness` — see `estop_verification.h` in
   `KilnFW/App/drivers/safety/` for exactly what is recorded and what later
   invalidates it (a `kiln`/`all`-scope factory reset). If either pole failed, **do not confirm** — fix the wiring
   and repeat this whole procedure from step 1.

**Two gaps this procedure — and every layer on this board — leaves open,
regardless of the result above:**

- **A welded line contactor.** If the contactor's contacts are physically
  stuck closed, dropping its coil (pole 1) does nothing, and neither
  firmware nor this procedure has a way to detect it (see "What is covered,
  and what is not" above; guard S3 will eventually report the current that
  keeps flowing, but that is a consequence, not a prevention).
- **Polarity.** There is none to choose: HIGH is pressed, always, so a cut
  signal line reads as a stop, never as silence (the old `ACTIVE_LOW` setting
  was removed 2027-01-01).

## Three things to know before touching this

**The isolated UART pin map is now a measurement, not a trace.** Measured on
the bench 2026-08-23: ESP TX is **GPIO5** (`DataToSafty`), ESP RX is **GPIO4**
(`DataFromSafty`), and `KILNCTL_SAFETY_TX_IO`/`RX_IO` default to 5/4. `SaftyFW`'s
own pins (`GP4` = TX, `GP5` = RX) never changed and were always right.

This was got wrong twice from the schematic before it was measured — once by
misreading U3's mirrored symbol, and once by trusting R15's position when R15
itself was wired to the wrong net. Do not re-derive it from the symbols; see
([`docs/HARDWARE.md`](docs/HARDWARE.md) §1) for the measurement and both
failures.

**Every relay on this board is a pilot relay, for galvanic isolation only** —
K4 included, and the schematic says so next to it. None carries element current;
they drive external contactors and SSRs. K4 must sit in series with whatever
energizes the load-switching stage, wired so that de-energized K4 = elements
dead. Loss of Pico power, a crash, a watchdog reset, and an unprogrammed Pico
must all land in that state ([`docs/HARDWARE.md`](docs/HARDWARE.md) §3).

**Flash and debug over SWD, and log over the link.** A CMSIS-DAP probe is wired
to the safety processor's SWD header, and `tools/PcTools/src/kilnctrl/debug_probe.py`
(`kiln_call(name="debug_program")`, `target/rp2040.cfg`, 5000 kHz) programs and
debugs it through the same OpenOCD substrate used for ESP flashing — reset,
halt, step and memory read/write are all exposed to an agent this way. The
Pico's console reaches the GUI as `kilnlink` LOG frames relayed by the ESP —
no extra cable ([`../../tools/PcTools/TODO.md`](../../tools/PcTools/TODO.md)).
The safety link itself now runs against the ESP (proven 2026-08-23 once the
baud rate was corrected to 9600 at the time — see `docs/HARDWARE.md` §1 for
that history and `KILNCTL_SAFETY_BAUD_RATE` in `KilnFW/App/drivers/Kconfig`
for the current value, now that the barrier is a digital isolator rather than
an optocoupler pair), but
`ota_update_pico` still cannot be used for first-flash bring-up because its
interlock requires an already-healthy safety link — a chicken-and-egg that SWD
flashing sidesteps.

**Do not connect USB to the Pico while `12v_Safty` is applied.** A1's 3V3 pin is
back-fed from the board's regulator with VSYS and VBUS unconnected; USB would
put the on-module regulator in contention with it. Flash over SWD
([`docs/HARDWARE.md`](docs/HARDWARE.md) §7).

## Related

- [`../CommonFW`](../CommonFW) — the shared link contract and codecs, linked by both firmwares
- [`../../tools/PcTools`](../../tools/PcTools) — one GUI and MCP server for both processors
- [`../KilnFW`](../KilnFW) — ESP32-S3 main controller firmware
- [`../../hardware/mainBoard`](../../hardware/mainBoard) — KiCad project; `output/kiln.pdf` is the
  authoritative schematic. **`kiln.net` is stale — do not trace from it.**
- [`../../hardware/SaftyThermocoupleBoard`](../../hardware/SaftyThermocoupleBoard) — the single-channel
  MAX31856 daughterboard on J7


---

## Completion checklist

High-level only — each document carries its own. Phases refer to [`TODO.md`](TODO.md).

- [x] **Phase 0** safety-UART pin map settled by measurement 2026-08-23 (ESP TX=GPIO5, RX=GPIO4); remaining Phase 0 blockers still open
- [ ] **Phase 1** `CommonFW` extracted and linked by both firmwares
- [x] **Phase 2** skeleton: GPIO6 low first, watchdog, task/core layout —
      done 2026-08-16, build-verified clean under the real toolchain, never
      run on hardware
- [ ] **Phase 3** thermocouple, with `~DRDY` interrupt and silence detection
- [ ] **Phase 4** guards as a pure function, host-tested, nuisance tests first
- [ ] **Phase 5** relay authority, safe state proven four ways, interlock polarity confirmed
- [ ] **Phase 6** current sensing, CT channel mapping confirmed before S3/S4 enabled
- [ ] **Phase 7** link: context, ceiling, clear, borrowed-source guards
- [ ] **Phase 8** telemetry and the ESP web GUI panel
- [ ] **Phase 9** commissioning, guard test matrix worked end to end, gaps recorded
- [ ] `SAFETY_MODEL.md`'s summary table updated with per-row verification state
- [ ] Board-change proposals for the next revision written up, not forgotten
