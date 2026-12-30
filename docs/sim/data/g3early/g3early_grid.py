#!/usr/bin/env python3
"""G3EARLY healthy-row grid (docs/sim/G3EARLY_STUDY.md section 3). Host simulation only.
usage: g3early_grid.py <sim_realexec.exe> <out.csv> [--tag t] [--workers 8] [--plants a,b] [--only substr]
Rows: plant x gains x start C x cone x current sensor x reading noise. First TRIP of each run is recorded."""
import sys, os, csv, re, subprocess, tempfile, shutil, json, time
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); D = os.path.join(HERE, "..")
OZ = os.path.join(D, "onezone"); G = os.path.join(D, "logtune2", "gains"); WORK = os.environ.get("G3E_WORK", os.path.join(HERE, "work"))
PROF022 = "RXPROF 30 cone 0 xc 0 lpc 1.82530647 planf 1 n 3 | 60 90 3600 150 486.1 0 60 586.1 600 | h10 cone 022\n"
CONE_PROF = {"022": 30, "04": 14, "6": 15}
def mkgains(name, src, extra_rxz=None):
    os.makedirs(WORK, exist_ok=True); f = os.path.join(WORK, name + ".txt")
    t = open(src).read()
    if extra_rxz: t = "\n".join(l for l in t.splitlines() if not l.startswith("RXZ") and not l.startswith("RXPLANT")) + "\n"; t = "\n".join(extra_rxz) + "\n" + t
    if "RXPROF 30 " not in t: t += PROF022
    open(f, "w", newline="\n").write(t); return f
def at_gains():
    rows = [json.loads(l) for l in open(os.path.join(D, "at_ownerkiln3", "results", "at_rows.jsonl"))]
    r = [x for x in rows if x["key"] == "base|cold|default|0|nom"][0]
    return mkgains("ATset", os.path.join(G, "L.txt"), r["rxz"])
PLANTS = {  # name: (env, gains list)
 "ownerkiln3": ({"RX_VARIANT": "5", "KILN_OWNERKILN_BRACKET": "nom", "RX_KILN_MAX": "1355"}, ["L", "B", "AT"]),
 "ownerkiln2": ({"RX_VARIANT": "4", "KILN_OWNERKILN_BRACKET": "nom", "RX_KILN_MAX": "1355"}, ["L", "B", "AT"]),
 "size_6h_3z": ({"RX_PRESET": "size_6h_3z"}, ["R3"]),
 "size_90min_3z": ({"RX_PRESET": "size_90min_3z"}, ["R3"]),
 "onezone_large": ({"RX_ONEZONE": "1", "RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_BIAS": "0.4", "RX_CTOT": "44000"}, ["R1"]),
}
def gfile(g):
    if g == "L": return mkgains("L", os.path.join(G, "L.txt"))
    if g == "B": return mkgains("B", os.path.join(G, "B.txt"))
    if g == "AT": return at_gains()
    if g == "R3": return mkgains("R3", os.path.join(OZ, "reh3_v0_c33000.txt"))
    if g == "R1": return mkgains("R1", os.path.join(OZ, "reh_v0_c44000.txt"))
def jobs(plants, only):
    for p in plants:
        env, gs = PLANTS[p]
        for g in gs:
            for st in (5, 10, 18, 25):
                for cone in ("022", "04", "6"):
                    for ct in (1, 0):
                        for nz in (0.0, 1.0):
                            key = "%s|%s|%d|%s|ct%d|n%.0f" % (p, g, st, cone, ct, nz)
                            if only and only not in key: continue
                            yield key, p, g, st, cone, ct, nz
TRIP = re.compile(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)[^\n]*?: ([^\n]*)$", re.M)
def run(exe, a, extra=None):
    key, p, g, st, cone, ct, nz = a
    env = dict(os.environ, RX_QUIET="1", RX_MAX_H="60", RX_FILE=gfile(g), RX_PROF=str(CONE_PROF[cone]), RX_START_C=str(st), RX_NOISE_C=str(nz), RX_SEED="11")
    for x in ("RX_NOCT",): env.pop(x, None)
    env.update(PLANTS[p][0])
    if not ct: env["RX_NOCT"] = "1"
    if extra: env.update(extra)
    cwd = tempfile.mkdtemp(prefix="g3e_")
    try: pr = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    t = pr.stdout + pr.stderr
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    tr = TRIP.search(t)
    return [key, p, g, st, cone, ct, nz, m.group(2) if m else "", m.group(3) if m else "?", m.group(4) if m else "?",
            ("START REFUSED" if "START REFUSED" in t else ""), tr.group(2) if tr else "", tr.group(3) if tr else "", tr.group(4) if tr else "", (tr.group(5)[:110] if tr else "")]
if __name__ == "__main__":
    exe, out = sys.argv[1:3]
    def arg(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
    W = int(arg("--workers", "8")); plants = arg("--plants", ",".join(PLANTS)).split(","); only = arg("--only", "")
    for g in ("L", "B", "AT", "R3", "R1"): gfile(g)
    done = set(); new = not os.path.exists(out)
    if not new: done = {r["key"] for r in csv.DictReader(open(out))}
    todo = [a for a in jobs(plants, only) if a[0] not in done]; print("todo", len(todo), flush=True)
    f = open(out, "a", newline=""); w = csv.writer(f)
    if new: w.writerow("key plant gains start cone ct noise hours finished faulted refused trip_h trip_zone trip_guard trip_text".split())
    with ThreadPoolExecutor(W) as ex:
        for row in ex.map(lambda a: run(exe, a), todo): w.writerow(row); f.flush()
