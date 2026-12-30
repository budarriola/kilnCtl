#!/usr/bin/env python3
"""G3EARLY review weld rows (docs/sim/G3EARLY_STUDY.md section 9). Host simulation only.
usage: g3early_review_weld.py <sim_realexec.exe> <out.csv> [--workers 8] [--only substr]
A relay welded on zone Z of a 3-zone plant (no noise), h10 cone 6 plan. Scenarios: aged50 / aged25 = the element of the zone is at that fraction from the start of the run (the stored model is the full one), the weld carries its current; the weld carries a fraction of the element power and current (RX_WELD_FRAC: weak element 0.5, 0.25;
partial conduction 0.2), the stored full-power rate is 2x / 4x too high (RX_MODEL_RATE_X on the zone), the sensor reads 0 A from the weld on (RX_CT_ZERO), the weld comes after a pause
(RX_PAUSE_AT_C 400, 1800 s pause, weld 120 s after the pause began). Injection: cold (true 5 C), 300 C, start of the peak hold. With and without a current sensor.
Columns: trip guard, time of the trip after the weld, the TRUE sensor-node temperature of the welded zone at the trip, its true peak over the run."""
import sys, os, csv, re, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import g3early_grid as G
import g3early_weld as W
SEED = 0x1234567
PLANTS = {k: W.PL[k] for k in ("ok3L", "sz6", "three")}
SCEN = {  # name: env extras; "{z}" is replaced by the zone
    "weak50": {"RX_WELD_FRAC": "0.5"}, "weak25": {"RX_WELD_FRAC": "0.25"},
    "aged50": {"RX_WEAK_FRAC": "0.5", "RX_WEAK_ZONE": "{z}"}, "aged25": {"RX_WEAK_FRAC": "0.25", "RX_WEAK_ZONE": "{z}"},
    "rate2": {"RX_MODEL_RATE_X": "2", "RX_MODEL_ZONE": "{z}"}, "rate4": {"RX_MODEL_RATE_X": "4", "RX_MODEL_ZONE": "{z}"},
    "partial": {"RX_WELD_FRAC": "0.2"}, "zero": {"RX_CT_ZERO": "1"},
    "pause": {"RX_PAUSE_AT_C": "400", "RX_PAUSE_S": "1800", "RX_FAULT_PAUSE": "120"},
    "pausez": {"RX_PAUSE_AT_C": "400", "RX_PAUSE_S": "1800", "RX_FAULT_PAUSE": "120", "RX_CT_ZERO": "1"},
    "full": {},
}
INJ = ["5", "300", "hold", "t2400"]
def one(exe, plant, scen, inj, z, ct):
    env = dict(os.environ, RX_QUIET="1", RX_MAX_H="60", RX_SEED=str(SEED), RX_NOISE_C="0", RX_FAULT="weld", RX_FAULT_ZONE=str(z))
    env.update(PLANTS[plant])
    if os.environ.get("G3E_PROF"): env["RX_PROF"] = os.environ["G3E_PROF"]  # G3EARLY review 2: 14 = the 60 C/h plan (cone 04) of the original fault, 15 = the 150 C/h plan (cone 6)
    for k, v in SCEN[scen].items(): env[k] = v.replace("{z}", str(z))
    if inj == "hold": env["RX_FAULT_HOLD"] = "1"
    elif inj == "t2400": env["RX_FAULT_T"] = "2400"
    elif not scen.startswith("pause"): env["RX_FAULT_AT"] = inj
    if not ct: env["RX_NOCT"] = "1"
    for k in [k for k, v in env.items() if v == ""]: del env[k]
    cwd = tempfile.mkdtemp(prefix="g3r_")
    try: pr = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    t = pr.stdout + pr.stderr
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    tr = re.search(r"^TRIP .*? t=(\d+) s \([\d.]+ h\) zone (-?\d+) (guard \d+|Pico S\d+)[^\n]*?\[true sensor node ([-\d.]+) ([-\d.]+) ([-\d.]+) C\]$", t, re.M)
    f = re.search(r"FAULT injected at (\d+) s \([\d.]+ h\): .*? zone (\d+) at true (-?\d+) C", t)
    trueC = tr.group(4 + z) if tr else ""
    pk = re.search(r"^RESULT .*? peakS ([-\d.]+) ([-\d.]+) ([-\d.]+) trips", t, re.M)
    peak = pk.group(1 + z) if pk else ""
    return [plant, scen, inj, z, ct, f.group(1) if f else "", f.group(3) if f else "", m.group(1) if m else "", m.group(3) if m else "?", m.group(4) if m else "?",
            tr.group(3) if tr else "", tr.group(1) if tr else "", trueC, (int(tr.group(1)) - int(f.group(1))) if tr and f else "", peak]
if __name__ == "__main__":
    exe, out = sys.argv[1:3]
    def arg(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
    Wk = int(arg("--workers", "8")); only = arg("--only", "")
    todo = []
    for p in PLANTS:
        for s in SCEN:
            for i in INJ:
                if s.startswith("pause") and i != "5": continue
                for z in (0, 1, 2):
                    for c in (1, 0):
                        if only in "%s|%s|%s|%d|%d" % (p, s, i, z, c): todo.append((p, s, i, z, c))
    f = open(out, "w", newline=""); w = csv.writer(f); w.writerow("plant scen inj zone ct inj_s inj_C end_s fin flt trip_guard trip_s trip_trueC delay_s peak_trueC".split())
    with ThreadPoolExecutor(Wk) as ex:
        for row in ex.map(lambda a: one(exe, *a), todo): w.writerow(row); f.flush()
