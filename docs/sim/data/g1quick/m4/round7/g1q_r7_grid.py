#!/usr/bin/env python
"""G1QUICK-M4 round 7: grids in the real executor (sim_realexec), origin/dev against this build. Same row parser as g1q_r6_weak_rows.py.
usage: g1q_r7_grid.py <dev exe> <now exe> <group> <out_csv> <scratch_dir> [--jobs N]
groups: 3z_h0_ct 3z_h10_ct 3z_h0_noct 3z_h10_noct (6 plants R_{0,1,2}_{22000,33000} x power 1.0/0.85/0.75/0.70 x model hold 1.0/1.6/2.4 times too low x own or QUICK gains = 144 rows; cone 6, hold 0 = RXPROF 1, hold 10 = RXPROF 15),
        1z_h0_ct 1z_h10_ct 1z_h0_noct 1z_h10_noct (RX_ONEZONE=1, the same plants x power 1.0/0.85/0.75/0.70 x model hold 1.0/2.4 x gains = 96 rows),
        stuck_nom (3 plants R_{0,1,2}_22000, power 1.0, nstuck 2/8 C under the setpoint from 300/500/680/900 C true, zone 0 and 1 = 48 rows; CT off),
        stuck_weak (R_2_22000 and R_2_33000 x power 0.75/0.70 x model hold 1.0/2.0 x stuck 2/8/20 C from 300/500/680/900/1100 C true, zone 1 = 120 rows; CT off), l3 (the one-zone 22000 J/C model hold 2.4 stuck 20 C below at 1100 C, plus neighbours)"""
import os, re, sys, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
BASE, NOW = [os.path.abspath(a) for a in sys.argv[1:3]]; SCR = os.path.abspath(sys.argv[5])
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
import itertools
def A(label, f, prof, env, ct=1):
    e = dict(RX_FILE=f, RX_PROF=str(prof), RX_QUIET="1", RX_MAX_H="48"); e.update(env)
    if not ct: e["RX_NOCT"] = "1"
    rows.append(dict(label=label, env=e, ct=ct))
GROUP, OUT_ = sys.argv[3], sys.argv[4]
plants = [(v, c) for v in (0, 1, 2) for c in (22000, 33000)]
def pf(v, c): return os.path.join(G1S, "R_%d_%d.txt" % (v, c))
if GROUP.startswith(("3z_", "1z_")):
    one = GROUP.startswith("1z_"); prof = 15 if "_h10_" in GROUP else 1; ct = 0 if GROUP.endswith("noct") else 1
    kxs = (1.0, 2.4) if one else (1.0, 1.6, 2.4)
    for (v, c), pw, kx, q in itertools.product(plants, ("1.0", "0.85", "0.75", "0.70"), kxs, (False, True)):
        f = variant_file(pf(v, c), "g_%d_%d_%s_%g_%d" % (v, c, pw, kx, q), q, kx)
        env = dict(RX_PWR_X=pw)
        if one: env["RX_ONEZONE"] = "1"
        A("%s v%d %d J/C power x%s model hold %.1f %s gains" % (GROUP, v, c, pw, kx, "QUICK" if q else "own"), f, prof, env, ct)
elif GROUP == "stuck_nom":
    for (v, c), at, bl, zn in itertools.product([(v, 22000) for v in (0, 1, 2)], (300, 500, 680, 900), (2, 8), (0, 1)):
        f = variant_file(pf(v, c), "sn_%d" % v, False, 1.0)
        A("stuck_nom v%d %d J/C stuck %d C under from %d C true zone %d" % (v, c, bl, at, zn), f, 1, dict(RX_FAULT="nstuck", RX_FAULT_AT=str(at), RX_FAULT_ZONE=str(zn), RX_STUCK_BELOW_C=str(bl)), 0)
elif GROUP == "stuck_weak":
    for c, pw, kx, at, bl in itertools.product((22000, 33000), ("0.75", "0.70"), (1.0, 2.0), (300, 500, 680, 900, 1100), (2, 8, 20)):
        f = variant_file(pf(2, c), "sw_%d_%g" % (c, kx), True, kx)
        A("stuck_weak %d J/C power x%s model hold %.1f stuck %d C under from %d C true zone 1" % (c, pw, kx, bl, at), f, 1, dict(RX_PWR_X=pw, RX_FAULT="nstuck", RX_FAULT_AT=str(at), RX_FAULT_ZONE="1", RX_STUCK_BELOW_C=str(bl)), 0)
elif GROUP == "l3":
    for (v, c), pr, q, ct in itertools.product([(v, c) for v in (0, 1, 2) for c in (22000, 33000)], (1, 15), (False, True), (0, 1)):
        f = variant_file(pf(v, c), "l3_%d_%d_%d" % (v, c, q), q, 2.4)
        A("l3 one-zone v%d %d J/C RXPROF %d model hold 2.4 stuck 20 C under from 1100 C true %s gains CT %d" % (v, c, pr, "QUICK" if q else "own", ct), f, pr, dict(RX_ONEZONE="1", RX_FAULT="nstuck", RX_FAULT_AT="1100", RX_FAULT_ZONE="0", RX_STUCK_BELOW_C="20", RX_MAX_H="60"), ct)
OUT = os.path.abspath(OUT_)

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
    r = dict(state="no result", end="", cone="", probes="", trips="", inj="")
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
    mi = re.search(r"^FAULT injected at (\d+) s", t, re.M)
    r["inj"] = mi.group(1) if mi else ""
    m = re.search(r"^G1PROBE .*? starts (\d+)", t, re.M)
    if m: r["probes"] = m.group(1)
    return r
def job(row): return row, parse(run(BASE, row)), parse(run(NOW, row))
with ThreadPoolExecutor(JOBS) as ex: res = list(ex.map(job, rows))
with open(OUT, "w", newline="") as f:
    w = csv.writer(f); w.writerow(["row", "dev state", "dev end", "dev cone bot mid top", "dev trips", "now state", "now end", "now cone bot mid top", "now probes", "now trips", "dev inject s", "inject s", "changed"])
    for row, b, m in res:
        same = (b["state"] == m["state"] and b["end"] == m["end"] and b["cone"] == m["cone"])
        w.writerow([row["label"], b["state"], b["end"], b["cone"], b["trips"], m["state"], m["end"], m["cone"], m["probes"], m["trips"], b["inj"], m["inj"], "" if same else "MOVED"])
print("rows", len(res), "moved", sum(1 for _, b, m in res if not (b["state"] == m["state"] and b["end"] == m["end"] and b["cone"] == m["cone"])))
