# Safety Processor Hardware Map

> **Status:** planning · **Last reviewed:** 2026-08-23
> **Keep this file current.** This is the authority for the safety domain: §1
> is a bench measurement, the rest is traced from the schematic. If the board
> is revised, update it in the same commit as the schematic and re-measure §1.
> If it disagrees with the board, **the board wins.** Checklist at the bottom.

Everything here was traced from **`hardware/mainBoard/output/kiln.pdf`** (KiCad 10.0.4,
the PDF added in commit `c50cded` "add pdf sch of same board"), cross-checked
against `hardware/mainBoard/SaftyProcessor.kicad_sch` and its child sheets. Where a
schematic *net name* and the silicon disagree, this file follows the silicon
and says so.

**Do not trace this board from `hardware/mainBoard/kiln.net`.** That netlist is dated
`2026-07-19`, its `(source)` field still points at the pre-move
`kilnCtl\kiln.kicad_sch`, and it disagrees with the current schematic in at
least three places (see [Stale sources](#stale-sources) at the bottom). It is
almost certainly the origin of the two errors in `firmware/KilnFW/docs/HARDWARE.md`
corrected below.

The safety processor is a **Raspberry Pi Pico (RP2040)**, designator **A1**,
on sheet `/SaftyProcessor/`. It sits in the `GND_Safty` ground domain, which
shares no connection with `GND_Main` except through the isolation barrier
below.

> **2026-08-25 update: the barrier is no longer three optocouplers.** The two
> UART lines (`DataToSafty`/`DataFromSafty`) used to cross through a TCMT1109
> optocoupler pair, U2/U3 (with R7/R12/R15); that pair has been removed and
> replaced by **U6, a single ADuM1201WT digital isolator**, non-inverting,
> with one channel per direction. The fault line is untouched and still
> crosses through its own TCMT1109 optocoupler, U1. Most of §1 below —
> the pin-direction measurement, the fault-line behaviour, and the "why two
> schematic traces both failed" history — still describes the current board.
> The inversion analysis and the 9600 baud figure describe the *retired*
> U2/U3 pair and are marked HISTORY below; they no longer apply to U6.

---

## 1. The isolated link, settled by measurement

> **This section used to argue a pin map from the schematic. Two such
> arguments were made, from different evidence, and both were wrong. The map
> below is a bench measurement.**

| ESP32-S3 GPIO | Net | Direction |
|---|---|---|
| **GPIO4** | `DataFromSafty` | ESP **RX** — driven by U6's VOA output, pin 2 (push-pull CMOS, not an open collector). The current schematic has no R15 (or R7/R9/R12) and no pull-up on this net; whether one is physically fitted is unverified |
| **GPIO5** | `DataToSafty` | ESP **TX** — drives U6's VIB input, pin 3 |
| GPIO6 | `Fault` | ESP **output** (this was always right; still through U1, unchanged) |

`KilnFW`: `KILNCTL_SAFETY_TX_IO = 5`, `KILNCTL_SAFETY_RX_IO = 4`.
`SaftyFW`: `SAFTYFW_PIN_UART1_TX = GP4`, `SAFTYFW_PIN_UART1_RX = GP5` —
unchanged, these were always correct, and the direction/polarity of each net
is unchanged by the 2026-08-25 rework — only the part providing the isolation
is different.

The barrier parts, current as of 2026-08-25:

| Part | Driven by | Output | Therefore |
|------|----------------|-----------------------|-----------|
| U1 (opto) | `Fault`, main side, via R11 390R | collector = Pico `mainFault` (GP10) + R8 1k pull-up to 3.3v_Safty; emitter = GND_Safty | ESP **drives** fault into the Pico |
| U6 (VIB -> VOB) | `DataToSafty`, main side (VIB, pin 3) | Pico `PicoRx` (GP5) at VOB, pin 6; no pull-up in the schematic | `DataToSafty` = **ESP TX** |
| U6 (VIA -> VOA) | `PicoTx` (Pico GP4), safety side (VIA, pin 7) | `DataFromSafty` (ESP GPIO4) at VOA, pin 2, main side | `DataFromSafty` = **ESP RX** |

**HISTORY — the table above described U2/U3 (the retired optocoupler pair)
until 2026-08-25:**

| Opto | Pins 1,2 (LED) | Pins 3,4 (transistor) | Therefore |
|------|----------------|-----------------------|-----------|
| U2 | `DataToSafty`, main side, via R12 390R | collector = Pico `PicoRx` (GP5) + R9 1k pull-up to 3.3v_Safty; emitter = GND_Safty | `DataToSafty` = **ESP TX** |
| U3 | `PicoTx` (Pico GP4), **safety** side, via R7 390R | collector = `DataFromSafty` (ESP GPIO4), main side; emitter = `MainProcessorDataGnd` | `DataFromSafty` = **ESP RX** |

### The measurement (2026-08-23, against the retired U2/U3 pair)

Both boards powered, `gpio_probe` on the ESP over its USB-serial bridge,
`pico_gpio` on the Pico over SWD — each processor reached by a path that is
not the link under test. Readings cross-checked against the GPIO input
registers over the debuggers (`GPIO_IN_REG` 0x6000403C on the ESP,
`SIO_GPIO_IN` 0xD0000004 on the Pico).

| Step | Driven | Read | Result |
|---|---|---|---|
| A | ESP GPIO5 = high | Pico GP5 | **low** — U2's LED lit |
| A | ESP GPIO5 = low | Pico GP5 | **high** — R9 pulls up |
| B | Pico GP4 = high | ESP GPIO4 | **low** — U3's LED lit |
| B | Pico GP4 = low | ESP GPIO4 | **high** — R15 pulls up |
| control | Pico GP5 driven high, then low | ESP GPIO4 | **no change** — it is the Pico's own receiver |
| C | ESP GPIO6 = high (fault asserted) | Pico GP10 | **low** — U1's LED lit |
| C | ESP held in reset (GPIO6 high-Z) | Pico GP10 | **high** — R8 pulls up |

Since 2026-12-28 `gpio_probe` refuses GPIO4/5 (and every pin of the relay expander, the PC link and the fault line) and
refuses while anything may heat, so this measurement can no longer be repeated through the probe; use the debuggers.

Register-level corroboration: ESP `GPIO_IN_REG` `0xAC000381` -> `0xAC000391`
(exactly bit 4) when Pico GP4 went low; Pico `SIO_GPIO_IN` `0x02031B82` ->
`0x02031BA2` (exactly bit 5) when ESP GPIO5 went low; ESP `GPIO_OUT_REG`
(0x60004004) `0x00064740`, bit 6 set, with the fault asserted. Every crossing
inverts, in both directions and on the fault line — three for three.

> **The fault line fails de-asserted.** Step C's last row is the one to design
> around: with the ESP dead, unpowered or held in reset, U1's LED is dark and
> R8 holds `mainFault` **high**, which reads as "the main controller is fine".
> `SaftyFW` must infer a dead main controller from UART silence. This line
> cannot tell it, and treating a high `mainFault` as positive evidence of
> health is a fail-dangerous reading of it.

### Why two schematic traces both failed

Kept because the failure mode is instructive, and because it is the reason
this document now leads with a measurement.

1. The **first** trace read U3 with U1/U2's orientation. U3 is drawn mirrored,
   with its LED on the *safety* side, so that reading inverted the direction.
2. The **second** trace fixed the mirroring and concluded GPIO4=TX / GPIO5=RX,
   resting on what looked like decisive independent evidence: R15, a 1k
   pull-up, sat on GPIO5, and a pull-up belongs only on an open collector.
   That premise was true of the schematic and false of the board's intent —
   **R15 was connected to the wrong net.** The passive that was supposed to
   settle the question was itself the error.

   The same trace also missed that the top-level sheet **crossed the two
   hierarchical pins**: `MainControler`'s `DataToSafty` (an output) was wired
   to `SaftyProcessor`'s `DataFromSafty` (also an output), and the two inputs
   were wired to each other. That made the two names one net, which KiCad
   named after the main sheet, so "U3's collector is on `DataFromSafty`" and
   "GPIO4 is on `DataToSafty`" were simultaneously true statements about the
   *same* wire and looked like a contradiction.

Both schematic faults were corrected on 2026-08-22/23 (sheet pins uncrossed,
labels renamed to match, R15 moved onto the GPIO4 net) and the board was
reworked to match. The lesson that generalises: **a passive component's
position is only evidence if you have confirmed the passive is where it was
meant to be.** Symbol orientation and net names are weaker still.

### The rule that does survive tracing

Each optocoupler channel is unidirectional: a pin wired to an LED anode can
only be an output, a pin wired to a collector can only be an input. (This
still governs U1, the surviving fault-line optocoupler. It no longer governs
the UART pair, which crosses through U6's VIx/VOx pins instead — each of
U6's channels is unidirectional too, by which pin is a VIx input vs. a VOx
output, just not by an LED/collector distinction.) The 390 R / 1 k pattern on
U1 follows from the optocoupler rule rather than standing on its own: a 390 R
in series on the driven side, a 1 k pull-up on the open-collector side.

### HISTORY: what the docs always got right about U2/U3, and what changed on 2026-08-23 — none of this applies to U6

**This whole subsection describes the retired optocoupler pair. As of
2026-08-25, U6 (the ADuM1201WT that replaced U2/U3) does not invert either
direction, and neither firmware applies any line inversion on this link any
more — see the current state below the HISTORY block.**

The core inversion analysis under U2/U3 was: each direction crossed exactly
one optocoupler, and an optocoupler is an inverter — the driving side's logic
high lights the LED, the receiving side's collector is pulled low. So exactly
one inversion was needed per direction. What changed on 2026-08-23 was *where*
that inversion lived for the Pico -> ESP direction.

**ESP -> Pico (GPIO5, through U2)** was always correct: `KilnFW` applied
`UART_SIGNAL_TXD_INV` in the ESP UART peripheral, and the RP2040 side needed
nothing — its plain hardware UART read a standard-polarity idle-high on
GP5/`PicoRx` with no inversion, no PIO, and no external parts.

**Pico -> ESP (GP4, through U3) used to be wrong.** The RP2040's PL011 UART
peripheral has no line-inversion control at all — unlike the ESP, there was
no `uart_set_line_inverse()` equivalent to reach for. For a while `KilnFW`
compensated by also setting `RXD_INV` on its own UART, which produced correct
*data* (two inversions — U3's and `RXD_INV`'s — cancelling back to the right
logic level) but left GP4 driving its natural UART idle state, mark (high),
straight onto U3's LED — so U3 sat lit continuously between frames, not just
while transmitting.

The 2026-08-23 fix did not add UART-level inversion (there was none to add);
it used the RP2040's GPIO block instead, which supports an output-override,
applied downstream of the UART peripheral's own signal:

```c
gpio_set_outover(SAFTYFW_PIN_UART1_TX, GPIO_OVERRIDE_INVERT);
```

in `src/tasks/uart_owner.c`. This inverted GP4 at the pad, so idle mark
reached U3's LED as low — the LED was dark at idle, not lit — and R15's 1k
pull-up presented a correct, standard-polarity idle-high on ESP GPIO4.
Because the correction happened on the Pico's pad, `KilnFW`'s `safety_link.c`
applied `UART_SIGNAL_TXD_INV` only, **not** `RXD_INV`; GPIO4 needed no
inversion in the ESP UART peripheral. The invariant at the time was: exactly
one inversion per direction, applied once, whether in the ESP's UART
peripheral or the RP2040's GPIO pad override.

**Current state (2026-08-25 on):** U6 is non-inverting on both channels, so
neither the `gpio_set_outover(..., GPIO_OVERRIDE_INVERT)` call above nor
`KilnFW`'s `UART_SIGNAL_TXD_INV` applies any more — both have been removed
from their respective firmwares. Re-adding either would invert an
already-correct signal and break the link.

### HISTORY: the link's first end-to-end traffic, and the old optocoupler baud ceiling

With the corrected pins flashed, `GET_LINK_STATS` initially still read `sent
26, received 0, timeouts 26` — the pin map and electrical path were proven,
but nothing was arriving. The remaining cause was the UART baud rate: the
TCMT1109 optocouplers and R15's 1k pull-up then fitted could not switch fast
enough for 115200. Measured 2026-08-23, walking the rate down with both sides
changed together and the Pico transmitting a status frame every 500 ms:

| Baud | Result |
|-----:|--------|
| 115200 | zero frames received, ever |
| 57600 | zero frames received, ever |
| 38400 | ~80% received (53 of 66), errors climbing |
| 19200 | clean over a short window (20 of 20), but ~10% lost over a longer one (107/118, then 117/134) |
| 9600 | received tracks sent one for one over minutes (48/52, then 72/75) — the committed value for as long as U2/U3 were fitted |

Both firmwares hardcoded **9600** at the time — `KILNCTL_SAFETY_BAUD_RATE` in
`KilnFW`, `UART_OWNER_BAUD_RATE` in `src/tasks/uart_owner.c` here — with no
negotiation, and raising it needed a faster optocoupler or a real line driver
in place of the TCMT1109/R15 pair. **That constraint belonged to the
optocoupler pair, not to either UART peripheral, and no longer applies now
that U6 (an ADuM1201WT digital isolator) has replaced it (2026-08-25).**

A fresh sweep against U6, 2026-08-25, 60 seconds continuous per rate with
both sides rebuilt and reflashed for each rate: 921600, 460800 and 230400 all
passed clean (zero new crc/framing, length-mismatch, crc-mismatch or resync
counts over the window, status replies still answering every 500 ms poll); a
negative control (ESP at 230400 against a Pico deliberately left at 115200)
failed in 3 seconds, proving the test can fail. The chosen value is
**230400**, two standard steps below the fastest passing rate (921600). See
`KILNCTL_SAFETY_BAUD_RATE` in `KilnFW/App/drivers/Kconfig` for the full table
and current value — that file is the single source of truth for this number,
not this one.

**A static GPIO high/low test across this link passes at any baud rate**,
because both an optocoupler and a digital isolator carry a DC level perfectly
well; only a bit that switches fast enough to matter exposes any real
ceiling. That is exactly why the old optocoupler ceiling took so long to
find — §1's coordinated drive/read test above had already proven the wiring
in both directions, so suspicion fell on framing, device/task ids and line
inversion instead, all of which were in fact already correct.

With the baud corrected, the link works end to end: `safety_get_status()` on
the ESP side returns real telemetry (link up, safety thermocouple invalid with
no sensor fitted, all three currents 0.00 A, a few hundred milliseconds old).

**Superseded 2026-08-24: the safety MAX31856 and a real thermocouple are now
physically populated** on `hardware/SaftyThermocoupleBoard/` (§8 below) — the
"no sensor fitted" reading above was true only through that date. Verified
live: `link up; heating enable granted; safety thermocouple valid | 30.20 C
(CJ 28.08 C)`, status flags `0x21` = `LINK_UP | TEMP_VALID`. See §5 below for
what that changes about S5's masking of every other guard, and `TODO.md`'s
"An uncommissioned safety processor grants heating enable" for a separate,
still-open finding from the same bench session.

Saleae capture under real traffic, to prove baud and framing together in one
trace, is still worth doing (`tools/PcTools/TODO.md` §2) but is no longer
blocking.

---

## 2. Pico (A1) pin map

Traced from `kiln.pdf` p.2. This table is authoritative for `SaftyFW`.

| Pico pin | GPIO | Net | Direction | Notes |
|---|---|---|---|---|
| 1 | GPIO0 | `MISO` | in | SPI0 RX from MAX31856 |
| 2 | GPIO1 | `CS0` | out | MAX31856 `~CS`, active low. **10k pull-up to 3.3v_Safty** |
| 4 | GPIO2 | `CLK` | out | SPI0 SCK |
| 5 | GPIO3 | `MOSI` | out | SPI0 TX |
| 6 | GPIO4 | `PicoTx` | out | UART TX, no pad inversion (`gpio_set_outover(GPIO_OVERRIDE_INVERT)` was removed 2026-08-25 along with U2/U3) → U6 VIA input (pin 7) → U6 VOA output (pin 2) → ESP GPIO4 (`DataFromSafty`) |
| 7 | GPIO5 | `PicoRx` | in | UART RX ← U6 VOB output (pin 6), driven by ESP GPIO5 (`DataToSafty`) into U6 VIB (pin 3). No pull-up in the current schematic (the old R9 is gone); idle level is set by the isolator output |
| 9 | GPIO6 | `saftyRelay` | out | Q4 gate → K4 coil. **High = relay energized**. **R65 10k pull-down to GND_Safty** (main schematic SSD.kicad_sch's SaftyRelay sub-sheet; R34 drawn once, instanced per channel -- this channel's instance is R65) holds the gate LOW whenever nothing is actively driving it (RP2040 reset, or the pad left high-Z) |
| 10 | GPIO7 | `SDA` | i/o | I2C0 SDA, **R48 2.2k pull-up**, out to J7 pin 6. Nothing answers today |
| 11 | GPIO8 | `SCL` | out | I2C0 SCL, **R49 2.2k pull-up**, out to J7 pin 8 |
| 12 | GPIO9 | `estop` | in | J1 terminal. **R10 1k pull-up + C3 0.01uF**. See §5 |
| 14 | GPIO10 | `mainFault` | in | U1 collector. **R8 1k pull-up. Active LOW.** See §4 |
| 15 | GPIO11 | `thermoFault` | in | MAX31856 `~FAULT`, active low. **R1 10k pull-up** |
| 16 | GPIO12 | `thermoDrdy` | in | MAX31856 `~DRDY`, active low. **R2 10k pull-up** |
| 31 | GPIO26 / ADC0 | `Current1` | analog | Current-sense channel 1 |
| 32 | GPIO27 / ADC1 | `Current2` | analog | Current-sense channel 2 |
| 34 | GPIO28 / ADC2 | `Current3` | analog | Current-sense channel 3 |
| 33 | AGND | `GND_Safty` | — | |
| 35 | ADC_VREF | — | — | **C2 2.2uF to GND_Safty only.** See §6 |
| 36 | 3V3 | `3.3v_Safty` | **power in** | **Back-fed. See §7 — read this before plugging in USB** |
| 17,19,20 | GPIO13/14/15 | — | — | Unconnected |
| 21,22,24–27,29 | GPIO16–22 | — | — | Unconnected |
| 30 | RUN | — | — | Unconnected. No external reset |
| 37 | 3V3_EN | — | — | Unconnected |
| 39,40 | VSYS, VBUS | — | — | **Unconnected** |

Also on the sheet: R3 10k to `GND_Safty` and R4/R5/R6 10k to `3.3v_Safty` on
the SPI group — verify which line each lands on at bring-up before assuming a
default state for MISO/CLK/MOSI.

`firmware/KilnFW/docs/HARDWARE.md`'s Pico section is **correct** on this map (GPIO7/8 =
SDA/SCL, GPIO11/12 = thermoFault/thermoDrdy). The stale `kiln.net` disagrees;
ignore it.

**On-board flash: 2MB.** A1 is a stock Raspberry Pi Pico (`PICO_BOARD=pico` in
`firmware/SaftyFW/CMakeLists.txt`, not `pico_w`/`pico2`/a custom board file),
so its onboard QSPI flash is fixed by Raspberry Pi's own board design at
`PICO_FLASH_SIZE_BYTES = 2 * 1024 * 1024` (pico-sdk's
`src/boards/include/boards/pico.h`) — a hardware fact of the stock board, not
a sourcing ambiguity like the ESP32-S3 module's flash was. TODO.md item 10.1.

---

## 3. Safety relay K4 — the most important system-level constraint

Sheet `/SaftyProcessor/SaftyRelay/` (`SSD.kicad_sch`), `kiln.pdf` p.3.

- **K4 = EE2-12NUH**, 12 V coil from `12v_Safty`, contacts out to **J10**
  (Phoenix 1935174, 3-pin; pin 1 NO / pin 2 COM / pin 3 NC per the table below, schematic evidence only).
- Coil low-side switched by **Q4 (BSS138P)** from `saftyRelay` (GPIO6).
  **GPIO6 high = coil energized.** D8 (SS16FP) is the flyback.
- R66/R67 (the "shorting resistors" alternative) are marked **DNP** — K4 is
  the populated option.
- Contact pins 3, 4 and 5 are unconnected (netlist-confirmed); 8/9/10 go to J10 pins 1/2/3.

The schematic carries this note next to K4:

> **"This relay is not rated for use with heaters"**

**This is by design, not a limitation.** Every relay on this board — K1, K2,
K3, K5 on the main domain and K4 on the safety domain — is a **pilot relay,
present for galvanic isolation only**. None of them ever carries element
current. They exist to drive large external contactors and SSRs, with the
mechanical isolation of a relay contact between the logic and whatever switches
the load.

So "the safety processor cuts power using its relay" is true, but it acts one
stage removed: K4 controls what energizes the load-switching devices. The system
topology `SaftyFW` is written against:

```
   mains ──> [ line contactor ] ──> [ SSRs ] ──> heating elements
                    ^                  ^
                    │ coil             │ control
              ┌─────┴──────┐      K1/K2/K3/K5 pilot relays
  K4 contact ─┤            ├── E-stop      (main processor)
 (safety proc)└────────────┘   (in series)
```

**K4 must be in series with whatever energizes the load-switching stage** — the
line contactor's coil is the right place, because it is upstream of the SSRs and
in a different technology, so K4 can defeat a shorted SSR. Wired so that:

- **K4 energized (GPIO6 high) = heating permitted.** De-energized = contactor
  drops = elements dead.
- Therefore **loss of Pico power, a firmware crash, a watchdog reset, or an
  unprogrammed Pico all result in the contactor being open.** The safe state is
  the state that requires no working software to reach. This polarity is not
  negotiable and every part of `SaftyFW` depends on it.

Two things this topology does and does not buy you, stated plainly:

- It **does** defeat a welded/shorted SSR, because the contactor is upstream of
  the SSRs and in a different technology. That is the single most valuable
  thing this board can do, and it is the reason guard **S3** exists.
- It does **not** defeat a welded *contactor*. Nothing on this board can. If the
  contactor's own contacts weld, guard S3 will detect current-with-no-heat-
  commanded and report it, K4 will drop, and the current will keep flowing.
  That is a real, unclosable-in-firmware gap and it belongs in the safety case,
  not buried in a comment.

**J10 pin identification (traced 2026-08-16, from the K4 symbol's drawn rest
position in `SSD.kicad_sch` — pin 9 is the common/armature, and the drawn
contact blade rests on pin 10):**

| K4 pin | Function | J10 pin |
|---|---|---|
| 8 | NO | 1 |
| 9 | COM | 2 |
| 10 | NC | 3 |

**Wire the line contactor's coil through J10 pins 1 (NO) + 2 (COM).** J10 pin 3
(NC) must not be used for the coil — that pairing stays energized whenever K4
is dead, which is the exact failure this interlock exists to prevent. This
reading comes from the symbol's drawing convention (no NC/NO/COM silkscreen or
schematic text label exists on J10 itself), so it is schematic evidence, not a
measurement — **confirm with a continuity check on the physical board before
final wiring.**

---

## 4. `mainFault` (GPIO10) — and why it is not sufficient

U1's collector, R8 1k pull-up to 3.3v_Safty.

| ESP `Fault` (GPIO6) | U1 LED | GPIO10 reads | Meaning |
|---|---|---|---|
| high | lit | **LOW** | ESP is asserting a fault |
| low | dark | HIGH | ESP says it is healthy |
| ESP unpowered / absent / in reset | dark | **HIGH** | *also reads "healthy"* |

**`mainFault` is active low, and its failure mode is fail-danger.** A dead,
absent, crashed-before-boot, or unpowered main controller is
indistinguishable on this line from a healthy one. There is no hardware path
that fixes this — it is one LED and one pull-up.

The consequence is a firmware requirement, not a nice-to-have: **the UART
liveness timeout, not the fault line, is the real detector of a dead main
controller.** The fault line only carries the cases where the ESP is alive
enough to say so. Guard **S6** is built around this and treats the two signals
as independent evidence, never as redundant copies of each other.

---

## 5. E-stop (GPIO9)

J1 (Phoenix 1935161, 2-pin; pin 1 `GND_Safty`, pin 2 the `estop` net) → GPIO9, with **R10 1k pull-up to 3.3v_Safty** and
**C3 0.01uF** to ground (a ~10 µs RC — noise filtering only, not debounce).

Because of the pull-up, the only fail-safe wiring is a **normally-closed**
contact to `GND_Safty`:

| GPIO9 | Contact | Meaning |
|---|---|---|
| LOW | closed | E-stop healthy, heating permitted |
| HIGH | open — button pressed, **or a broken wire, or nothing fitted** | **STOP** |

Wired this way, a cut cable, a pulled connector and a pressed button all read
identically, and all read as *stop*. That is the correct behaviour and it is
what `SaftyFW` assumes.

**On an unwired board GPIO9 floats high and the E-stop reads permanently
asserted**, which is why bring-up needs either the button fitted or a
deliberate jumper to `GND_Safty`.

> **CORRECTED 2026-09-08 — a contact IS fitted on this bench board.** The
> "Checked 2026-08-16: no jumper is currently fitted anywhere on the `estop`
> net" claim that used to open this paragraph was a *schematic* observation,
> and it went stale the moment someone fitted one physically. GPIO9 reads
> **LOW** over SWD (`pico_gpio_read(9)`, re-confirmed 2026-09-08), so the
> input is held closed/healthy.
>
> **That state is the DEFAULT and the preferred safe-to-fire state** (owner
> decision 2026-09-08). Note (2027-01-01): the polarity is now fixed (HIGH = pressed, section 5.2), so a
> LOW reading means the input is held closed/healthy, which is not a fault condition.
>
> **CLOSED, 2026-09-10 — pole 1 will not be wired on this fixture.** Owner
> decision, verbatim: "im not going to wire the double pole switch on the
> fixture. consider it closed so long as the signal is checked and acted on."
> §5.1's pole 1 (in series with the external line contactor coil) stays
> permanently unwired here; §5.1's coverage table already states plainly what
> that means and does not mean. The remaining bar — pole 2 read, debounced,
> and acted on — is met and hardware-independently verified end to end by
> `firmware/SaftyFW/test/test_estop_deenergizes_relay.c`; see §5.1 for the
> safety consequence of skipping pole 1. This closes the "fit the double-pole
> switch" action item below; do not re-open it for this fixture.
>
> Do not read the table above and assume the pin's state — read the pin. The
> 2026-08-16 line above sat here wrong for three weeks, which is the same
> class of stale hardware claim that cost a day of thermocouple diagnosis.

The schematic-only statement still holds for a *freshly built* board: an
as-built board

**History, 2026-08-24 (the measurement the correction above is built on):**
GPIO9 measured **low** over SWD, so a contact IS present on the physical bench
board -- E-stop reads healthy and S7 does not trip there. This mattered because `discrete_task.c` had the polarity
inverted until 642dd54, which decoded this healthy low as *pressed* -- masked
only because S5 (no safety TC fitted, at the time this bug was live) latched
first and `safety_guards_tick()` early-returns while any trip is latched.

**Update, same date, later in the session: the safety MAX31856 and a real
thermocouple were physically fitted** (§8 below), so "no safety TC fitted"
above is now a historical statement about the board's state *during* the
E-stop polarity investigation, not its current state. With a valid reading,
S5 no longer latches on boot, and the masking this note describes no longer
applies to any guard checked after S5 in `safety_guards_tick()` — see
`GUARD_TEST_MATRIX.md` §6a for the full re-derivation of which guards that
actually un-blocks versus which stay blocked on an unrelated commissioning
gap.

with no switch attached will read STOP until one of the two is added. Do not
"fix" this by inverting the sense in
firmware; inverting it makes the broken-wire case read as *healthy*, which
converts the one thing on this board that is honestly fail-safe into one that
is not. **There is no option to turn the emergency stop off** (owner rule
2027-01-01). If a build genuinely has no E-stop button, fit a wire across the
two J1 terminals (a physical, visible, removable object) rather than a
`#define` or a setting. **Fitting that wire is the user's acceptance** that the
kiln runs with no emergency stop and must be switched off at the breaker; no
setting, tick box or typed reason takes its place. The controller also takes
the test confirmation (`POST /api/estop/verify`) only after its own board has
seen the input pressed (`estop_seen`), so a wire fitted from the start, never
seen open, cannot be confirmed: take it out once (breaker off) so the input
reads pressed, then fit it again (breaker off), see "not pressed", clear the
stop, and confirm.

Debounce in software: 50 ms of settled state before acting on a change.

### 5.1 Intended wiring — double pole, and the input is NOT the interlock

**Owner's design, stated 2026-09-08.** The E-stop is a **double-pole,
normally-closed** switch. As built today the board offers only J1, a 2-pin
terminal block on the `estop` net — traced 2026-09-08, that net reaches
**A1 (GPIO9), R10, C3 and J1 and nothing else**, and in particular it does not
touch K4's coil, Q4, or J10. So **the board as drawn supports pole 2 only**;
pole 1 is external wiring the owner must add, and no board change is needed to
add it.

| Pole | Where it goes | Role |
|---|---|---|
| 1 | **In series with the large safety relay's coil circuit** — the external line contactor coil, the same circuit K4's contact carries via J10 pins 1 (NO) + 2 (COM), §3 | **The interlock.** Opening it drops the contactor by physics. No firmware, no processor, no logic. |
| 2 | **J1**, NC contact to `GND_Safty` | **Telemetry.** Tells the safety processor that power was cut, so it can trip, report and latch. |

Note "the large safety relay" is the **external line contactor**, not K4. K4 is
a pilot relay (§3, "not rated for use with heaters") and its coil is powered
from `12v_Safty` and low-side switched by Q4 — that coil circuit is entirely
on-board and has no terminal a switch could be inserted into. The relay whose
coil the E-stop breaks is the contactor.

**Firmware's response — a third, independent action.** On a debounced
assertion, guard S7 trips immediately, and `safety_core_task()` commands
`relay_owner_command_trip()`, which drives `SAFTYFW_PIN_RELAY` (GPIO6) low and
latches `RELAY_OWNER_STATE_TRIPPED`. So the firmware **de-energizes K4 as well
as reporting** — deliberately redundant with pole 1, on the principle that the
wiring may be wrong. Properties, all host-tested in
`firmware/SaftyFW/test/test_estop_deenergizes_relay.c`:

- **Idempotent.** E-stop is a level, not an edge. `safety_guards_tick()`
  early-returns while any trip is latched, so a button held for hours issues
  exactly one relay command — no thrash, no queue spam, no relay wear.
- **Independent of the ESP link.** The whole path is `discrete_task` →
  `safety_guards` → `relay_owner`, all local. An E-stop is precisely when the
  link may also be down.
- **Fails safe if the command fails.** `relay_owner`'s queue is 4 deep and
  never blocks, so a send can be dropped. `s_trip_command_owed` latches the
  moment the trip is decided and is re-derived every tick from the send's
  *actual* result (`relay_trip_command_still_owed()`), so a dropped command is
  retried every 100 ms until it lands, and success is never assumed.

**Coverage, honestly.** Pole 1 covers a dead, crashed, unpowered or
unprogrammed safety processor — the firmware cannot help there. The firmware
command covers a single-pole switch, a failed pole-1 contact, or coil power
reaching the contactor from somewhere it should not. **Neither covers a welded
line contactor** (§3) — S3 reports it and the current keeps flowing. And a
board wired with pole 2 but *not* pole 1 leaves K4's own contact as the only
barrier, which is exactly the single point of failure the series contact
exists to remove.

**Decision, 2026-09-10: pole 1 stays unwired on this fixture, permanently.**
Owner, verbatim: "im not going to wire the double pole switch on the fixture.
consider it closed so long as the signal is checked and acted on." Pole 2 plus
the firmware response above is what this board runs on from here forward —
verified by `firmware/SaftyFW/test/test_estop_deenergizes_relay.c` and by the
bench-verification procedure in `firmware/SaftyFW/README.md` /
`estop_verification.c`. The consequence, stated once and plainly rather than
argued: **with pole 1 unwired, the E-stop is firmware-mediated only** — it
depends on the safety processor actually running and reaching this trip path,
where a hardware-interrupting series pole would cut power regardless of
firmware state (a dead, crashed, unpowered or unprogrammed RP2040 defeats the
firmware path but not a wired pole 1, per the coverage paragraph above). On
this ~4 W, 120 V bench fixture (`CLAUDE.md`/memory: "Bench is a ~4 W test
fixture") that gap is immaterial — the fixture cannot become dangerous even
with the E-stop wholly inert, which is part of why heat runs on it are
pre-authorized. **A real kiln installation is a different judgement and wants
pole 1 wired in series with the contactor coil**, exactly as §5.1 designs it;
this decision closes the item for this fixture only, not as general guidance.

### 5.2 Fixed polarity -- and what replaced the polarity setting

**Owner rule 2027-01-01, replacing the 2026-09-08 configurable-polarity
decision:** "There should be no option to turn the emergency stop off. If the
user doesn't want to use the emergency stop, they must hardwire it into a
condition that says the user accepts that it runs." The wire across the two J1
terminals **is** that acceptance.

The polarity is therefore **fixed: GPIO9 HIGH means pressed**. Param `0x0212`
(`estop_active_level`) keeps its place in the tables (ids are permanent, no
remap, no protocol or record-format change) but only `0` is accepted and it
reads back `0`. Record offset 236 is reserved: written `0`, never read, so an
old record holding `1` (active-low) loads as nothing and the next write stores
`0`. The ESP refuses a direct write of `1` with a plain sentence, and a kiln
package or backup that still carries `1` pushes `0` in its place without
blocking the rest. A board wired the other way round now reads "pressed" and
will not heat -- the intended safe end.

| GPIO9 | Meaning |
|---|---|
| LOW | contact or wire closed: healthy |
| HIGH | button pressed, broken wire, nothing fitted (R10 pull-up): **STOP** |

Every one of those failures, including a missing button, reads as *stop*; the
only way to run without a button is the wire.

`discrete_task` samples the pin directly (`discrete_pin_policy_estop_asserted()`),
debounced by the fixed compile-time 50 ms (SAFTYFW_ESTOP_DEBOUNCE_MS); the stored 0x0502 value is not used for this input. Host-tested in
`test/test_estop_deenergizes_relay.c`, `test/test_discrete_task_loop.c` and
`test/test_discrete_pin_policy.c`.

**The board must have seen the input open before a confirmation is taken.** The
ESP records "seen pressed" (link up and the safety processor's debounced input
reads pressed) in its own flash, kept over a power cycle, and
`POST /api/estop/verify` answers 409 unless that record exists, the link is up
and the input now reads not pressed. A successful confirmation uses the record
up. The flag is shown on `/api/status` as `estop_seen` and opens the tick box
in setup step 9. A kiln verified before this rule stays verified.

---

The user-facing version of §5.1/§5.2, written for someone doing the wiring
rather than reading an audit, is in [`../README.md`](../README.md) § "Wiring
the E-stop". **Keep the two in agreement** — a wiring instruction that
differs between two files is how someone wires it wrong.

---

## 6. ADC reference

**ADC_VREF (pin 35) is on a net with nothing but C2 (2.2 µF) to GND_Safty.**
That is the normal arrangement for a Pico module: ADC_VREF is fed on-module
from the 3.3 V rail through a filter, and the header pin is a decoupling /
measurement point. C2 is the intended filter cap.

The practical consequence is that **the ADC's reference is the Pico module's
own 3.3 V rail**, which here is being back-fed from `3.3v_Safty` (§7). So
every current reading is *ratiometric against a rail this board does not
regulate for precision*. Ripple on `3.3v_Safty` appears directly as current-
reading noise.

For a **fault detector** this is entirely acceptable — the guards use
generous thresholds and long windows precisely because the measurement is not
laboratory-grade — but it does mean **the reference is not stable enough to
justify tight current thresholds**, and it must be measured on the bench
before any threshold is committed. See `CURRENT_SENSE.md` §5.

Recommended: use the RP2040's internal band-gap ADC channel and the on-module
`VSYS/3` divider at startup as a coarse sanity check that the rail is where it
should be, and refuse to trust current readings if it is not.

---

## 7. Power — read this before connecting USB

- **`3.3v_Safty` is generated on the main board** by IC5 (MAXM17572 buck module) from
  `12v_Safty` (J19 input, SMAJ24CA TVS; IC7, also a MAXM17572, makes `5v_Safty`).
- **A1 pin 36 (3V3) is connected directly to `3.3v_Safty`.**
- **A1 pins 39 (VSYS) and 40 (VBUS) are unconnected. Pin 37 (3V3_EN) is
  unconnected.**

So the Pico is **back-powered through its 3V3 output pin**, bypassing its own
RT6150 buck-boost regulator entirely and driving that regulator's output
backwards.

> ⚠️ **Do not connect USB to the Pico while `12v_Safty` is applied, until this
> has been checked on the bench.** With USB attached, VBUS powers the
> on-module RT6150, which will try to drive 3.3 V into the same node that IC5
> is already driving. Two regulators fighting over one rail is at best noisy
> and at worst destroys one of them.

This is a hardware review item as much as a firmware one. Options, in the
order the plan recommends evaluating them:

1. **Fit A1 by soldering, and flash over SWD** (SWCLK/SWDIO/GND on the Pico's
   3-pin debug header) with an external probe — a second Pico running
   `debugprobe`, or a Picoprobe/CMSIS-DAP unit. No USB, no contention, and it
   matches the project's existing OpenOCD-over-JTAG workflow for the ESP32.
   **This is the recommended path** and it is what `TODO.md` phase 0 assumes.
2. Socket A1 and pull it to flash over USB on the bench. Workable, but a
   socketed safety processor in a kiln is a vibration/oxidation liability.
3. Cut the 3V3 feed and power the Pico from `5v_Safty` into VSYS through a
   Schottky, which is the arrangement the Pico datasheet actually endorses for
   external power alongside USB. **This is a board change, and is the right
   fix for the next revision.**

Whichever is chosen, `SaftyFW` must **never** assume USB is available at
runtime — no `stdio_usb`, no USB CDC console as the primary log path. Logging
goes over the isolated UART to the ESP (which already forwards it to the PC),
with an optional SWD/RTT path for development.

---

## 7b. Bench connections for programming, debug and console

What physically has to be attached to A1 beyond the board itself.

### The one device that covers both jobs

A **Raspberry Pi Debug Probe**, or a spare Pico flashed with `debugprobe`
firmware. Either presents two interfaces over a single USB cable to the PC:

- **CMSIS-DAP SWD** — programming, reset, halt/step, memory read/write via
  OpenOCD (`tools/PcTools/TODO.md`, "Debug and programming").
- **A USB-serial UART bridge** — an ordinary console, with no USB connected to
  the Pico itself.

Any CMSIS-DAP, J-Link or ST-Link works for the SWD half, but most do not include
the UART bridge, which is the reason to prefer the Debug Probe.

> **There are now two Raspberry Pi Debug Probes on the bench, and they are
> electrically indistinguishable** (same VID/PID, `2E8A:000C`) — only the
> adapter serial number tells the safety processor's probe apart from
> `SimFW`'s. Grabbing the wrong one and connecting OpenOCD will succeed
> either way, since both targets are RP2040, so a successful connection
> proves nothing about which board it reached. (SimFW's own
> `docs/BENCH_RUNBOOK.md` §1.4, which used to carry the two serials and
> which one is safety-only, was removed with SimFW 2026-08-28; the safety
> probe's serial is pinned in `tools/PcTools/src/kilnctrl/debug_probe.py`'s
> `adapter_serial` and its comment on `PeerConfig`.) See that file for why
> the OpenOCD build on this bench cannot select between them by serial at
> all.

### SWD — 3 wires

The Pico's DEBUG pads are on the module's short edge and are **not part of the
40-pin numbering**, so the main board does not connect to them at all. They are
accessed on the module directly.

| Probe | Pico DEBUG pad |
|---|---|
| SWCLK | SWCLK |
| GND | GND |
| SWDIO | SWDIO |

> **Check physical access before soldering A1 down.** Fitting a 3-pin header on
> the DEBUG pads at build time is cheap insurance against a safety processor
> that cannot be reprogrammed in place.

### Console UART — 3 more wires, on GP16/GP17

UART1 is taken by the isolated link (GP4/GP5), so the console must use **UART0**.
Of UART0's three possible pin pairs, GP0/GP1 and GP12/GP13 are both partly used
by this board — **GP16/GP17 is the only free pair**:

| Probe UART | Pico | Function |
|---|---|---|
| RX | **GP16** (pin 21) | UART0 TX |
| TX | **GP17** (pin 22) | UART0 RX |
| GND | any GND pin | |

Free GPIOs on this board, for reference: **GP13, GP14, GP15, GP16, GP17, GP18,
GP19, GP20, GP21, GP22**. GP20/GP21 are UART1's alternate pair and cannot be
used — UART1 is already the isolated link.

**RTT over the SWD wires is the alternative** and needs no UART pins at all. Use
it when GP16/GP17 are inaccessible on an assembled board; use the UART bridge
when you want a console without a debugger attached.

### No external reset

**RUN (pin 30) is unconnected**, so there is no hardware reset line. OpenOCD
resets over SWD, which is sufficient for development. A wire from RUN to a
button — or to the probe — is worth considering at build time for the same
reason as the DEBUG header.

### ⚠️ Any PC connection into the safety domain bonds the grounds

This applies to **SWD and USB alike**, and it is the constraint most likely to
be overlooked.

A debug probe, or a USB cable to the Pico, ties `GND_Safty` to the PC's ground.
If the ESP32 is **also** plugged into the same PC, then `GND_Main` and
`GND_Safty` are bonded through the PC and **the isolation barrier is bypassed
for the duration.**

The isolation barrier parts (U1's optocoupler and U6's digital isolator)
still carry the signals, but the thing they exist to provide — galvanic
separation — is not present while you are debugging. Consequences:

- **Never debug the safety domain from a PC with mains-referenced load wiring
  connected.** Bench work only, with the contactor side disconnected.
- Isolation cannot be *tested* while a probe is attached; that check has to
  happen with everything unplugged.
- Mitigate with an isolated USB hub, or a laptop running on battery, if the
  bonding is a problem for a particular measurement.

**This is the strongest argument for the ESP-relayed log path**
(`firmware/CommonFW/docs/LINK_PROTOCOL.md`, LOG relay): it is the only console route with
**no PC connection to the safety domain at all**, so isolation stays intact and
it works in the deployed system rather than only on the bench.

### If USB on the Pico is wanted anyway

`stdio_usb` is the normal Pico workflow and it does work — but on this board it
needs the power feed fixed first (§7), because A1's 3V3 is back-fed and USB puts
the module's regulator in contention with IC5.

**Bodge for the current board**, which is also the right fix for the next
revision: cut the feed to A1 pin 36 (3V3) and instead feed **`5v_Safty` — already
present on J7 pin 2 — into VSYS (pin 39) through a Schottky**. VSYS is the
endorsed external-power input precisely because the module already diode-ORs it
against USB VBUS, so external power and USB then coexist safely. VSYS accepts
1.8–5.5 V, so 5 V less a Schottky drop is comfortably in range.

The ground-bonding caveat above still applies afterwards. Fixing the power feed
makes USB *electrically* safe; it does not restore isolation.

## 8. Safety thermocouple (J7)

Main board **J7** is a 2x06 1.27 mm header on the **safety** domain, carrying
the Pico's SPI and I2C out to the separate `hardware/SaftyThermocoupleBoard/` project:

| Pin | Signal | | Pin | Signal |
|---|---|-|---|---|
| 1 | 3.3v_Safty (via **R51, 0R**) | | 2 | 5v_Safty |
| 3 | `thermoFault` | | 4 | `thermoDrdy` |
| 5 | `MOSI` | | 6 | `SDA` |
| 7 | `MISO` | | 8 | `SCL` |
| 9 | `CLK` | | 10 | GND_Safty |
| 11 | `CS0` | | 12 | GND_Safty |

The daughterboard is the same design as `hardware/ThermocoupleBoard/` with **one**
MAX31856 populated, and makes its own analog 3.3 V with an LT1962.

**Confirmed physically fitted and working, 2026-08-24** — this section
described the intended design from the schematic before that date; §1 and
§5 above previously recorded the bench with no sensor actually populated
here. As of 2026-08-24 a real MAX31856 and thermocouple are on this
connector and reporting valid readings over the link.

Driver consequences (all of which `firmware/KilnFW/docs/MAX31856.md` already documents
for the identical part — **read it, and port rather than reinvent**):

- SPI **mode 1** (CPOL=0, CPHA=1). The part is rated to 5 MHz, but the master
  is **capped at 4 MHz** (`SPI_OWNER_BAUDRATE_HZ`, enforced by a
  `_Static_assert` in `src/spi_owner.c`): the cap is an owner decision (2026-10-06): 4 MHz is ample for the
  MAX31856 conversion rates and faster SPI is not needed. (It was originally
  set for the SimFW bench fixture, deleted 2026-08-28; that is no longer the
  reason.) KilnFW holds its master to the same ceiling. The RP2040's SPI0 on
  GPIO0/1/2/3 supports this natively; `CS0` is driven manually as a GPIO
  rather than by the SPI block, so a multi-byte register burst stays in one
  chip-select frame.
- `~DRDY` (GPIO12) and `~FAULT` (GPIO11) are **real Pico GPIOs with 10k
  pull-ups** — unlike the main board, where the equivalents hang off the
  SX1509 and cost an I2C transfer to read. The safety processor can therefore
  use a true `~DRDY` **interrupt** and read a conversion the moment it is
  ready. Use it; do not poll.
- **`~FAULT` is a level, not an edge**, in the comparator fault mode this
  family of firmware uses. Read the SR register for the reason.

The I2C bus (GPIO7/8, 2.2k pull-ups, out to J7 pins 6/8) has **no device on
it** in the current design. `SaftyFW` should leave it unconfigured — not
half-initialised — and `TODO.md` tracks it as a deliberate no-op.

### 8.1 Before a firing: the safety TC must actually be attached to J7

The daughterboard's MAX31856 being populated (above) is not the same fact as
a thermocouple probe being plugged into it. **S5** (`safety_guards.c`, see
`SAFETY_MODEL.md` §4) trips whenever the safety processor's own thermocouple
reading is invalid past its grace period — no `~DRDY` edge (part not
converting: open circuit / no probe on J7), a SPI transfer failure, a NaN
reading, or the MAX31856's own `~FAULT` pin asserted (open TC, over/under
voltage, bad cold-junction). This is a **different failure** from the
CR1-verify class (`s_tc_type_verified`, `max31856_reconfig_retry.h`): that one
means the part answered but its config readback didn't match what was
programmed; S5 means the part isn't giving the safety processor a usable
temperature at all, most often because no probe is connected.

**Bench checklist before requesting a firing:** confirm a working
thermocouple is plugged into the daughterboard at J7 (not just the daughterboard
itself being present), then read back `safety_get_status()` /
`GET /api/safety/status` and confirm it does **not** read "safety TC
invalid" before proceeding. A fresh trip with `trip_reason 5` after power-up
is the expected, correct behavior of a safety processor with no temperature
reference — it is not a firmware defect, and there is no commissioning/bench
mode that allows firing without a real safety thermocouple attached.

---

## 9. Current sense

Three identical channels, sheets `/SaftyProcessor/CurrentSense{,1,2}/`, into
ADC0/1/2. The analog front end is **not** a raw AC feed — it is a precision
rectifier with a 1-second peak hold, and that single fact drives most of the
current-sensing firmware design.

**`CURRENT_SENSE.md` is the full treatment. Read it before writing any ADC
code.** Summary of what is on the board, per channel (channel 1 designators):

| Part | Value | Role |
|---|---|---|
| J13 / J15 / J17 | SJ2-35813B | 3.5 mm jack — CT input (the fitted option) |
| J12 / J14 / J16 | 1935161 | screw-terminal CT input — **DNP** |
| R72 / R78 / R84 | 100R 1W | burden — **DNP** ⇒ a **voltage-output CT** is required |
| R90 | 1M | input bleed / DC return to GND_Safty |
| R43 | 10k | rectifier input resistor |
| C44 | 4.7 pF | shunt cap from the U8A summing node (after R43) to GND_Safty |
| D12, D13 | BZX84C3V3 ×2, back-to-back | bidirectional clamp on the U8A summing node (after R43, **not** on the jack) |
| U8A | AD8542 (dual) | inverting precision half-wave rectifier |
| D14, D15 | SS16FP | the rectifier's two diodes |
| R46 | 7.15k | rectifier feedback ⇒ **gain = 7.15k/10k = 0.715** |
| R77 ∥ C57 | 1M ∥ 1 µF | **peak hold, τ = 1 s decay** |
| U8B | AD8542 | unity-gain buffer → ADC |

The three headline consequences:

1. **The ADC sees a rectified peak envelope, not a waveform and not an RMS
   value.** `V_adc ≈ 0.715 × V̂_ct`. No fast sampling task is needed; a slow
   periodic read is correct.
2. **The response is asymmetric.** Rise is one mains half-cycle (~8 ms); decay
   is exponential with **τ = 1 s**, so ~3 s to fall to 5 %. Every current-based
   guard window must be longer than that decay, or it will fire on the tail of
   a legitimately-ended heating burst.
3. **`R72` being DNP means the CT must be self-burdened (voltage output).**
   Fitting a current-output CT (e.g. an SCT-013-**000**) with no burden puts an
   open-circuit CT secondary across D12/D13 — the clamp survives it, but the
   reading is garbage. The CT is not on the BOM; it is an operator-supplied
   part and its V/A figure is a **calibration constant, never a derived one**.

**Netlist trace of the fitted channel (2026-10-07):** J17 tip (pin 2; sleeve and ring both
`GND_Safty`, TIP_SWITCH unconnected) → R45 10k → U9 pin 2 summing node (R115 1M tip-to-GND
bleed, C50 4.7 pF and D20/D21 clamp from that node to GND, D22/D23 rectifier diodes, R89 1M ∥ C73
1 µF hold) → U9B buffer (pin 7 tied to pin 6) → `Current3` → A1 pin 34 (GPIO28/ADC2). R50 7.15k
runs from the summing node to the `Current3` buffer output (feedback taken after D22/the hold node).
Channels 1 and 2 are the same with J13/U8/R46 → GPIO26 and J15/U7/R47 → GPIO27. No current-sense
net reaches the ESP.

**2026-09-05: a CT is now fitted and confirmed working**, on `Current3`
(GPIO28/ADC2, above) only — Current1/Current2 remain unpopulated. It is a
1A:1V current transformer with a measured **~+59 mV DC offset**, and it reads
the **summed current of all heaters**, not any one zone — this is not a
per-zone install and cannot distinguish which zone is drawing current. See
ROADMAP.md for the calibration and guard-coverage follow-up.

---

## 10. Stale sources

Recorded so the next person does not repeat the trace:

| Source | Status | Evidence |
|---|---|---|
| `hardware/mainBoard/output/kiln.pdf` | **current** | KiCad 10.0.4; values match the `.kicad_sch` sources; added by commit `c50cded` |
| `hardware/mainBoard/*.kicad_sch` | **current** | spot-checked `CurrentSense.kicad_sch` — R43 10k, R46 7.15k, U8 AD8542, matches the PDF |
| `hardware/mainBoard/kiln.net` | **deleted 2026-08-16** | was dated 2026-07-19; `(source)` was the pre-move `kilnCtl\kiln.kicad_sch`; said U10–U12 are LMV321 with 47k/475k (board has AD8542 with 10k/7.15k), put the safety MAX31856 on the main board (it is on the daughterboard via J7), and put `thermoFault`/`thermoDrdy` on GPIO7/8 (they are on GPIO11/12) |
| `firmware/KilnFW/docs/HARDWARE.md` | **corrected 2026-08-23** | Pico pin map, J7 table and power notes always matched. The optocoupler table was corrected 2026-08-16 and corrected again 2026-08-23, this time against a measurement |
| `firmware/KilnFW/docs/SAFETY_LINK.md` | **corrected 2026-08-23** | "Trap 1" has now been wrong twice, in opposite directions; see §1 for both failures |
| `hardware/mainBoard/*.kicad_sch` (safety link) | **fixed 2026-08-22/23** | top-sheet `DataToSafty`/`DataFromSafty` pins were crossed, labels disagreed between sheets, and R15 sat on the TX net. All three fixed and the board reworked |
| `ltspice/currentMon.asc` | **matches the built circuit** | same topology and same 10k/7.15k/1M/1µF values as the schematic; a genuinely useful model, see `CURRENT_SENSE.md` |

**`kiln.net` was deleted** — `TODO.md` item 0.4, done. Leaving a stale netlist
in the tree next to a correct schematic is how the first pair of errors got
into the documentation. The second pair came from a *correct* reading of an
*incorrect* schematic, which no amount of tree hygiene would have caught —
only the bench measurement in §1 did.


---

## Completion checklist

**Verify before writing firmware**
- [x] §1 pin/direction mapping **confirmed electrically 2026-08-23**: coordinated GPIO drive/read on both processors, both data directions and the fault line, cross-checked at register level over JTAG/SWD. ESP GPIO5 = TX, GPIO4 = RX. Supersedes the 2026-08-18 manual inspection, which agreed with the then-current (wrong) schematic
- [x] `KilnFW` safety-UART pins corrected (TX→4, RX→5) and its docs fixed (2026-08-16)
- [x] K4 interlock topology identified from the schematic (J10: 1=NO, 2=COM, 3=NC; §3) — [ ] **still needs confirming on the physical part**, the symbol-drawing convention this reading rests on is not a silkscreened label
- [ ] De-energized K4 proven to open the contactor on the real wiring
- [x] E-stop circuit confirmed normally-closed by design (§5); GPIO9 reads LOW on the bench board = healthy = the default, preferred safe-to-fire state (§5.2) — [ ] the intended double-pole switch (§5.1) still needs fitting, and pole 1 in series with the contactor coil is external wiring the owner must add
- [ ] Pico power/flash path decided; **USB-vs-back-fed-3V3 contention checked**
- [ ] Debug probe obtained (Raspberry Pi Debug Probe or a spare Pico running `debugprobe`)
- [ ] **DEBUG pads accessible** — 3-pin header fitted before A1 is soldered down
- [ ] Console decided: UART0 on **GP16/GP17**, or RTT over SWD
- [ ] GP16/GP17 physically reachable, if the UART console is chosen
- [ ] RUN (pin 30) reset wire considered at build time
- [ ] **Ground-bonding understood**: any PC debug connection bypasses the isolation barrier; no mains-referenced load wiring attached while debugging
- [ ] CT type confirmed voltage-output (R72 is DNP)
- [x] `hardware/mainBoard/kiln.net` regenerated or deleted (deleted, 2026-08-16)

**Record**
- [ ] Board revision this trace corresponds to, written at the top
- [ ] Any discrepancy found against this document corrected **here**, not worked around
