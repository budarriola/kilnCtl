#!/usr/bin/env python3
"""G3PULSE passive-zone weld rows (docs/sim/G3PULSE_STUDY.md section 5). Host simulation only.
usage: g3pulse_passive_weld.py <sim_realexec.exe> <out.csv> [--workers 6]
ownerkiln3 gains L on the 40 C/h plan (RX_PROF 41, the end zones drive, the middle zone is passive for the first hours), start 5 C, no noise, a relay welded on zone Z at RX_FAULT_T seconds.
Modes: full (the sensor reads the weld current), zero (the sensor reads 0 A from the weld on, RX_CT_ZERO), partial (the weld carries 0.2 of the element, RX_WELD_FRAC), weak (0.5).
The exe must be run from a scratch directory; the gains file with the 40 C/h plan is written to G3E_WORK (default ./work)."""
import sys, os, csv, re, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.join(HERE, "..", "g3early"))
import g3early_grid as G
LINE40 = "RXPROF 41 cone 19 xc 19 lpc 1.82530647 planf 0.999968349 n 3 | 40 600 0 150 956.798828 0 60 1056.79883 600 | 40 C/h to 600 C, cone 04 tail\n"
MODES = {"full": {}, "zero": {"RX_CT_ZERO": "1"}, "partial": {"RX_WELD_FRAC": "0.2"}, "weak": {"RX_WELD_FRAC": "0.5"}}
def one(exe, gfile, zone, t, mode):
    env = dict(os.environ, RX_QUIET="1", RX_MAX_H="60", RX_FILE=gfile, RX_PROF="41", RX_START_C="5", RX_NOISE_C="0", RX_SEED="11",
               RX_FAULT="weld", RX_FAULT_ZONE=str(zone), RX_FAULT_T=str(t))
    env.update(G.PLANTS["ownerkiln3"][0]); env.update(MODES[mode])
    cwd = tempfile.mkdtemp(prefix="g3pw_")
    try: pr = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    s = pr.stdout + pr.stderr
    f = re.search(r"FAULT injected at (\d+) s .*? zone (\d+) at true (-?\d+) C", s)
    tr = re.search(r"^TRIP .*? t=(\d+) s \([\d.]+ h\) zone (\d+) (guard \d+|Pico S\d+)[^\n]*?\[true sensor node ([-\d.]+) ([-\d.]+) ([-\d.]+) C\]$", s, re.M)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", s, re.M)
    true_c = tr.group(4 + int(zone)) if tr else ""
    return [zone, t, mode, f.group(3) if f else "", m.group(3) if m else "?", m.group(4) if m else "?", tr.group(3) if tr else "", tr.group(1) if tr else "", true_c,
            (int(tr.group(1)) - int(f.group(1))) if tr and f else ""]
if __name__ == "__main__":
    exe, out = sys.argv[1:3]
    W = int(sys.argv[sys.argv.index("--workers") + 1]) if "--workers" in sys.argv else 6
    g = G.gfile("L"); gf = os.path.join(G.WORK, "L_p41.txt"); open(gf, "w", newline="\n").write(open(g).read() + LINE40)
    todo = [(z, t, m) for z in (0, 1, 2) for t in (1500, 3000, 6000) for m in MODES]
    fh = open(out, "w", newline=""); w = csv.writer(fh); w.writerow("zone inj_s mode inj_C fin flt trip_guard trip_s trip_trueC delay_s".split())
    with ThreadPoolExecutor(W) as ex:
        for row in ex.map(lambda a: one(exe, gf, *a), todo): w.writerow(row); fh.flush()
