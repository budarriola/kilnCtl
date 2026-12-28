# LCD preview program

Runs the **real** LCD pages (`firmware/KilnFW/App/drivers/ui`) on the **real** LVGL source (`firmware/KilnFW/components/lvgl`) as a
Windows program without a window. No UI file is copied or changed. The panel is **480 x 320** (landscape, display rotation 1 in the
firmware's sdkconfig), RGB565, same fonts and LVGL settings as the kiln.

It cannot reach a kiln: it reads the scenario file and its command lines, nothing else. It links only `kernel32` (the C runtime is
built in), no socket, HTTP, serial or USB code; `test_lcd.py` checks the imported libraries and symbols on every run.

## Build and run
- `powershell -ExecutionPolicy Bypass -File build_lcd.ps1` builds `build\lcd_preview.exe` (ignored folder, never committed). Same MSVC
  Build Tools as `firmware\KilnFW\App\test\build_host_tests.ps1`; nothing is installed. First build about 1 to 4 minutes, later ones a few seconds.
- Protocol (text lines on stdin, frames on stdout):
  `scenario <file>`, `press <x> <y>`, `release`, `unit C|F`, `speed <n>` (0 = paused), `frame`, `quit`.
  `frame` answers `FRAME 480 320 307200` plus 307200 bytes RGB565 little endian. Extra for tests: `advance <ms>` (move all clocks on).
  A new `scenario` after the pages exist makes the program start a fresh worker (the pages keep file-scope state built for one
  scenario); that is invisible to the caller. The worker dies with the program (Windows job object).
- `python test_lcd.py [--scenarios DIR] [--out DIR]` (or `run_lcd_tests.ps1`, which builds first). PNGs of every page go to `--out`.
- Helpers used by the tests: `lcdshot.py` (driver, writes PNGs) and `walk.py` (page coordinates).

## Stand-ins for the layers below the UI
Everything below answers from the scenario (`scenarios/FORMAT.md`) or with a fixed invented value. No control, guard, autotune,
storage or network code runs. Actions (start, stop, pause, resume, clear trip, units, profile save/delete) only change memory.

| File | Replaces | Answers |
|---|---|---|
| `host_port.c` | `lvgl_port.c`, `lvgl_mem_psram.c`, `ui_worker.c`, screen idle blanking | display (partial render into a 480x320 frame buffer), touch through LVGL's normal pointer input with the device's touch-group arbitration, LVGL allocator, time (LVGL, firmware clock and scenario clock follow `speed`), worker jobs run at once, the protocol |
| `scenario.c` | (new) | scenario file reader, clock, example temperature curves |
| `standins_run.c` | dashboard status, executor, cooling service, zones config accessors, thermocouple owner, autotune state, unit setting | kiln status, run state, kiln temperature log (the curve sampled backwards), cooling banner data, zone names/masks, C/F |
| `standins_prof.c` | profile store, live edit, live decision | three invented profiles in memory; save/delete change that list; live edit steps |
| `standins_sys.c` | config file layer (`pref_cfg_fs`, `cfg_fs`), Wi-Fi, web login store, crash/boot history, relay wear, board temperatures, kiln settings files, safety parameter cache, credential-reset singleton | fixed values; **login accepts any input and discards it unread**; the physical credential-reset gesture clears nothing; no saved crash, no history |
| `shim/` | ESP-IDF headers (`esp_chip_info.h`, `esp_flash.h`, `esp_ota_ops.h`, `esp_heap_caps.h`), `sdkconfig.h`, `lvgl_port.h` | made-up heap/flash figures, the LVGL settings snapshot `lv_sdkconfig.h` (the `CONFIG_LV_*` lines of the generated sdkconfig), a `lvgl_port.h` without the panel SPI driver; `preview_prelude.h` is force-included (GCC `__attribute__`, `localtime_r`, include guard of the real `lvgl_port.h`, an MSVC `atomic_load` workaround) |

Real firmware modules linked unchanged (`extra_sources.txt`): `cooling_text`, `profile_feasibility`, `profiles_builtin`, `profiles_favorites`,
`login_backoff`, `touch_cal_store`, `auth_reset_gesture`, and the host fakes of `hwAbstraction` (key-value store, clock, system info).

Left out: touch calibration and touch test pages (the preview reports a self-calibrating panel, so they are not offered), screen blanking,
the "press for a log of tap targets" web tool. The shared LVGL settings snapshot is refreshed by hand when the firmware's sdkconfig changes.
