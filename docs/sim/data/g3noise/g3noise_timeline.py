#!/usr/bin/env python3
"""Task 1: reproduce the four G3NOISE rows (onezone1a noise sweep, noise 2 C p2p, no current sensor, harness default seed) and print the guard 3 timeline.
usage: g3noise_timeline.py <scratch sim_realexec.exe> <out_dir>   (G3N_DBG=2 prints every guard 3 tick and every rate window close)"""
import sys, os, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import g3noise_lib as L
exe, out = sys.argv[1:3]; os.makedirs(out, exist_ok=True)
ROWS = [dict(grp="fail", v=2, c=22000, pwr=0.8, prof=2), dict(grp="fail", v=2, c=22000, pwr=0.8, prof=16),
        dict(grp="fail", v=2, c=44000, pwr=0.9, prof=2), dict(grp="fail", v=2, c=44000, pwr=0.9, prof=16)]
for j in ROWS:
    r = L.run(exe, j, 2, 0, 0, extra={"G3N_DBG": "2"})
    t = r["text"]; tick = [l for l in t.splitlines() if l.startswith("G3N tick")]; win = [l for l in t.splitlines() if l.startswith("G3N WIN")]
    trip = int(r["trip_s"]) if r["trip_s"] else 0
    # the scratch guard clock counts calls (one per run second in a one-zone row), so G3N t= is the absolute run second
    def ab(l): return float(re.search(r" t=(\d+)", l).group(1))
    name = "v%d_c%d_p%s_%s" % (j["v"], j["c"], j["pwr"], L.PN[j["prof"]])
    with open(os.path.join(out, "timeline_%s.txt" % name), "w") as f:
        f.write("row %s noise 2 no CT seed default; trip %s s guard %s node %s C; heat-off ticks seen %d (the heat-off window is armed over %s)\n" % (name, r["trip_s"], r["trip_guard"], r["trip_C"], len(tick), "abs_s %.0f to %.0f" % (ab(tick[0]), ab(tick[-1]))))
        f.write("-- every rate window close (abs_s = absolute run second; el = seconds the guard's heat-off window has been armed; delta = reading minus the window-start baseline; rate = 60 s window rate; thr = trip rate)\n")
        for l in win: f.write("abs_s=%.0f %s\n" % (ab(l), l[4:]))
        f.write("-- last 130 ticks before the trip (reading, commanded duty, held flag, margin baseline)\n")
        for l in tick[-130:]: f.write("abs_s=%.0f %s\n" % (ab(l), l[4:]))
        f.write("-- TRIP line\n" + "\n".join(x for x in t.splitlines() if x.startswith("TRIP"))[:600] + "\n")
    print(name, r["trip_s"], r["trip_guard"], r["trip_C"], "windows", len(win), "ticks", len(tick))
