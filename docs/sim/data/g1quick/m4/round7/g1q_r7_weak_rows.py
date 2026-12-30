#!/usr/bin/env python
"""G1QUICK-M4 round 6, item 5: weak kilns and aged ownerkiln rows inside the real executor (sim_realexec), origin/dev against this build.
usage: g1q_r6_weak_rows.py <dev sim_realexec.exe> <now sim_realexec.exe> <out_csv> <scratch_dir> [--jobs N]
Rows: three-zone weak plants (R_2_22000 and R_2_33000, QUICK gains, CT on) at power x0.75 / x0.70 with the model hold 1.0 / 1.6 / 2.0 / 2.4 times too low, cone 6;
ownerkiln nominal bracket (cone 6 h10) at power x0.92 CT on, x0.85 CT off, x0.80 CT on with the model hold 1.3 times too low. Same parser as g1q_m4_rows.py."""
import os, re, sys, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
BASE, NOW, OUT, SCR = [os.path.abspath(a) for a in sys.argv[1:5]]
JOBS = int(sys.argv[sys.argv.index("--jobs") + 1]) if "--jobs" in sys.argv else 4
D = os.path.dirname(os.path.abspath(__file__))
SIM = os.path.abspath(os.path.join(D, "..", "..", ".."))
G1S = os.path.join(SIM, "g1slow_plants"); OK = os.path.join(SIM, "ownerkiln", "rows_r6")
os.makedirs(SCR, exist_ok=True)
QKP, QTI = 0.0101, 4896.0
def variant_file(src, tag, quick, kx):
    dst = os.path.join(SCR, tag + ".txt"); out = []
    for ln in open(src):
        if ln.startswith("RXZ "):
            if quick:
                ln = re.sub(r" kp \S+", " kp %g" % QKP, ln); ln = re.sub(r" ki \S+", " ki %g" % (QKP / QTI), ln)
            if kx != 1.0:
                ln = re.sub(r" k (\S+)", lambda m: " k %g" % (float(m.group(1)) * kx), ln, count=1)
        out.append(ln)
    open(dst, "w").write("".join(out)); return dst
rows = []
def add(label, file, prof, env, ct=1):
    e = dict(RX_FILE=file, RX_PROF=str(prof), RX_QUIET="1"); e.update(env)
    if not ct: e["RX_NOCT"] = "1"
    rows.append(dict(label=label, env=e, ct=ct))
for c in (22000, 33000):
    for pw in ("0.75", "0.70"):
        for kx in (1.0, 1.6, 2.0, 2.4):
            f = variant_file(os.path.join(G1S, "R_2_%d.txt" % c), "w_%d_%s_%g" % (c, pw, kx), True, kx)
            add("three-zone %d J/C, power x%s, model hold %.1f times too low, QUICK gains, cone 6, CT on" % (c, pw, kx), f, 1, dict(RX_PWR_X=pw))
OKF = os.path.join(OK, "rxfile_fire_nom_cton.txt"); OKN = os.path.join(OK, "rxfile_fire_nom_ctoff.txt")
OKE = dict(KILN_OWNERKILN_BRACKET="nom", RX_VARIANT="3", RX_MAX_H="48", RX_KILN_MAX="1355", KILN_TUBE_KILNMAX="1355")
for pw, ct, kx in (("0.92", 1, 1.0), ("0.85", 0, 1.0), ("0.80", 1, 1.3)):
    f = variant_file(OKF if ct else OKN, "ok_%s_%d_%g" % (pw, ct, kx), False, kx)
    add("ownerkiln nominal bracket cone 6 h10, power x%s, model hold %.1f times too low, CT %s" % (pw, kx, "on" if ct else "off"), f, 15, dict(RX_PWR_X=pw, **OKE), ct)
def run(exe, row):
    env = dict(os.environ)
    for k in list(env):
        if k.startswith("RX_") or k.startswith("KILN_"): env.pop(k)
    env.update(row["env"])
    cwd = tempfile.mkdtemp(prefix="g1qr6_", dir=SCR)
    try: p = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3400)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return p.stdout + p.stderr
def hm(s): s = int(round(float(s))); return "%d h %02d min" % (s // 3600, (s % 3600) // 60)
def parse(t):
    r = dict(state="no result", end="", cone="", probes="", trips="")
    m = re.search(r"^ROW .*? end of run (\d+) s = .*?finished (\d) faulted (\d)", t, re.M)
    if not m: return r
    end, fin, flt = m.group(1), m.group(2), m.group(3)
    r["end"] = hm(end) + " (%s s)" % end
    fs = re.search(r"^FINSHORT (.*?)(?: at | \(finished)", t, re.M)
    trip = re.search(r"^TRIP .*? t=(\d+) s .*? zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+[^:]*)", t, re.M)
    if flt == "1": r["state"] = "FAULT " + (("%s z%s at %s s" % (trip.group(3), trip.group(2), trip.group(1))) if trip else "")
    elif fs: r["state"] = "finished short (" + fs.group(1).strip()[:40] + ")"
    elif fin == "1": r["state"] = "finished"
    else: r["state"] = "unfinished"
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) .*? trips (\d+)", t, re.M)
    if m: r["cone"] = "%s %s %s" % m.group(1, 2, 3); r["trips"] = m.group(4)
    m = re.search(r"^G1PROBE .*? starts (\d+)", t, re.M)
    if m: r["probes"] = m.group(1)
    return r
def job(row): return row, parse(run(BASE, row)), parse(run(NOW, row))
with ThreadPoolExecutor(JOBS) as ex: res = list(ex.map(job, rows))
with open(OUT, "w", newline="") as f:
    w = csv.writer(f); w.writerow(["row", "dev state", "dev end", "dev cone bot mid top", "dev trips", "now state", "now end", "now cone bot mid top", "now probes", "now trips", "changed"])
    for row, b, m in res:
        same = (b["state"] == m["state"] and b["end"] == m["end"] and b["cone"] == m["cone"])
        w.writerow([row["label"], b["state"], b["end"], b["cone"], b["trips"], m["state"], m["end"], m["cone"], m["probes"], m["trips"], "" if same else "MOVED"])
print("rows", len(res), "moved", sum(1 for _, b, m in res if not (b["state"] == m["state"] and b["end"] == m["end"] and b["cone"] == m["cone"])))
