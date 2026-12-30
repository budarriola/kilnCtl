# Kiln UI preview

Look at the kiln's web pages and its small touch screen (LCD) on your own computer, with made-up example data. No kiln is needed.

## Start

Double-click `start_preview.cmd`. A black window opens (leave it open) and your browser shows the start page. Close the window to stop.
You need Python 3. The first start also builds the LCD picture, which takes a few minutes and needs the Visual Studio Build Tools and the `lvgl` part of this repository (`git submodule update --init firmware/KilnFW/components/lvgl`). If either is missing the web pages still work and the start page says in one sentence why there is no LCD.

## What you see

The start page opens on the example state "Heating", in Fahrenheit, signed in. At the top you choose the example state (first setup, idle, heating, holding, paused, paused with a safety trip (Resume is refused), held back, cooling with a silent safety processor, cooling, finished, finished short, fault, one thermocouple lost, autotune phases, update available, safety processor not answering, one-zone kiln), C or F, signed in or out, the screen width (phone, tablet, desktop) and the speed of time (x1, x60, paused).
The web page is shown with links to every page. The real LCD program runs next to it (above it on a narrow window) and you click it with the mouse as you would touch it. Both show the same example kiln.

## It cannot reach a kiln

The web part listens on this computer only and makes no outgoing connection. The LCD program has no network, serial or USB code at all. Everything is invented example data kept in memory; pressing Start, Stop or Save only changes the example. Tests prove this (see below).

## Tests

`powershell -ExecutionPolicy Bypass -File tools\ui_preview\run_tests.ps1` runs the web tests and the LCD tests together (it builds the LCD program first). `tools\check_ui_preview.ps1` runs the same in the repository checks.

## Where things are

- `serve.py`: the web server. It reads the kiln's real page files each time, so a changed page shows after a reload.
- `scenarios/`: the example states (`FORMAT.md` explains the file).
- `lcd/`: the LCD program, which runs the kiln's real LCD pages on the real LVGL source. `lcd/README.md` lists the stand-ins used for everything below the pages.
