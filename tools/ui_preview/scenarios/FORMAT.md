# Scenario file format (UI preview)

One JSON file per example state in this folder (`<name>.json`). `serve.py` and the LCD program read the same files. All numbers are in C and seconds; the unit setting (C or F) is applied only when displaying. Everything is invented example data.

Time: a scenario clock `t` (seconds since the scenario was loaded, scaled by the speed x1, x60 or paused). Every curve below is a function of `t`, so the web part and the LCD show the same values at the same moment.

```json
{
  "format": 1,
  "name": "heating",                 // file name without .json
  "title": "Heating, three zones",   // shown on the start page
  "setup_complete": true,            // false = first setup, nothing configured
  "zones": 3,                        // 1..3
  "zone_names": ["Top", "Middle", "Bottom"],
  "thermocouple_lost": [false, false, false],   // per zone; lost sensor reads no value
  "safety_link": "ok",               // ok | down   (down = safety processor not answering)
  "trip": null,                      // or {"reason": "S1", "text": "Over temperature", "zone": 0}
  "run": {
    "state": "heating",              // idle | heating | holding | paused | held_back | cooling | finished | finished_short | fault | autotune
    "profile": "Cone 6 glaze",       // name shown, null when idle
    "segment": 2, "segments": 5,     // 1-based current segment
    "segment_kind": "ramp",          // ramp | hold
    "setpoint_c": 900,               // current target
    "peak_c": 1222,                  // optional: hottest zone value reached so far (done and fault states)
    "final_c": 1222,                 // peak of the profile
    "elapsed_s": 5400,               // at t = 0; the clock adds t while state is heating/holding/held_back/autotune
    "remaining_s": 21600,            // at t = 0; the clock subtracts t in the same states
    "held_back_zone": null,          // zone index that holds the others back, or null
    "finished_short_reason": null,   // text, only for finished_short
    "cost": 3.42,                    // example currency amount so far, or null
    "limit_h": 36,                   // optional (TIMELIMIT): the longest-firing limit in whole hours the board reports (default 36); an example for the dashboard's limit line and warnings
    "release_reason": 0,             // optional, finished_short: the board's release reason number (12 = stopped at the longest-firing limit)
    "warm": null,                    // optional (WARMNOTE): {"entry": 3, "start_c": 337.8, "relay": 4, "left_min": 72}: the firing joined the program at step 3 (1-based) on a kiln already at start_c; relay (1-4) with left_min > 0 is a relay step still running; the web page shows the kiln's sentence (web only)
    "weld_mask": 0                   // optional (WELD-REPORT): zone bits (1 = first zone) of a heater relay found stuck on; the web page and the LCD notice strip show the kiln's sentence
  },
  "temps": [                         // one entry per zone
    {"start_c": 410, "rate_c_per_min": 3.5, "min_c": 20, "max_c": 1230, "wobble_c": 0.6, "duty": 0.8, "current_a": 38.0}
  ],
  "cooling": {"rate_c_per_min": -1.2, "safe_open_c": 100},   // only for state cooling/finished
  "autotune": {                      // only for state autotune, else null
    "phase": "warming_up",           // warming_up | holding | relay | result_ready | result_refused
    "progress": 0.35,                // 0..1
    "text": "Warming up to the test level",
    "result": null                   // for result_ready: {"kp":..,"ki":..,"kd":..}; for result_refused: {"reason":"text"}
  },
  "elements": null,                  // optional (AGEFW-2): the element ageing result, {"state": "measuring|normal|weaker|stronger|zone_weaker|step|wiring|no_result", "zone": 0, "percent": 0, "counted": 0, "needed": 0, "stage": 0, "zones": 1} (zones: bit mask, optional); absent or null = no Elements card and no LCD line
  "update": {"available": false, "version": "1.2.3"},
  "web": {}                          // optional overrides used only by serve.py (LCD ignores it)
}
```

Rules: curve value for zone i at time t is `clamp(start_c + rate_c_per_min * t / 60, min_c, max_c) + wobble_c * sin(t / 37 + i)`. A paused clock freezes `t`. A zone with `thermocouple_lost: true` has no value. `state` values drive both the LCD pages and the web status; unknown extra keys are ignored by both readers.

Protocol between `serve.py` and the LCD program is in `UIPREVIEW_BRIEF.md`; the `scenario <file>` line gives the path of one of these files.
