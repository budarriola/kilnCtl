#!/usr/bin/env python
"""G1QUICK-M4 step 4: false-probe / false-trip exposure inside the real executor (sim_realexec), dev (base) against M4.
usage: g1q_m4_rows.py <base sim_realexec.exe> <m4 sim_realexec.exe> <out_csv> <scratch_dir> [--only a,b,c,d,e,f] [--jobs N]
Rows a..f of the package (host simulation only): a aged element (power x0.75 after the model was stored, QUICK-style gains Kp 0.0101 Ti 4896), b model hold too low (K x2, x2.4),
c slow heavily loaded kiln, d +20 C calibration offset, e the one-zone weak grid (fs_weak_fix_s1.csv, finish-short rows), f ownerkiln nom 3-zone cone 6 firing.
Every row runs on both executables; columns: end state, end time (h min), cone error per zone (bot mid top), probes (M4 only), trips."""
import os, re, sys, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
BASE, M4, OUT, SCR = [os.path.abspath(a) for a in sys.argv[1:5]]
ONLY = (sys.argv[sys.argv.index("--only") + 1].split(",") if "--only" in sys.argv else list("abcdef"))
JOBS = int(sys.argv[sys.argv.index("--jobs") + 1]) if "--jobs" in sys.argv else 4
D = os.path.dirname(os.path.abspath(__file__))
SIM = os.path.abspath(os.path.join(D, "..", ".."))                 # docs/sim/data
G1S = os.path.join(SIM, "g1slow_plants")                           # 3-zone plants: R_<variant>_<ctot>.txt; profiles 0 cone 04 h0, 1 cone 6 h0, 15 cone 6 h10
OZ = os.path.join(SIM, "onezone")                                  # one-zone plants: reh_v<variant>_c<ctot>.txt
OK = os.path.join(SIM, "ownerkiln", "rows_r6")
os.makedirs(SCR, exist_ok=True)
QKP, QTI = 0.0101, 4896.0
def variant_file(src, tag, quick=False, kx=1.0):
    """copy of an RXPLANT file with QUICK-style gains and/or the model gain K scaled (K x2.4 = the model hold duty 2.4 times too low)"""
    dst = os.path.join(SCR, tag + ".txt")
    out = []
    for ln in open(src):
        if ln.startswith("RXZ "):
            if quick:
                ln = re.sub(r" kp \S+", " kp %g" % QKP, ln); ln = re.sub(r" ki \S+", " ki %g" % (QKP / QTI), ln)
            if kx != 1.0:
                ln = re.sub(r" k (\S+)", lambda m: " k %g" % (float(m.group(1)) * kx), ln, count=1)
        out.append(ln)
    open(dst, "w").write("".join(out))
    return dst
Z1 = dict(RX_ONEZONE="1", RX_J7SRC="1", RX_J7_SHADOW="1", RX_J7_BIAS="0.4", RX_CT_ENV="1")
rows = []
def add(grp, label, file, prof, env=None, ct=1):
    e = dict(RX_FILE=file, RX_PROF=str(prof), RX_QUIET="1")
    e.update(env or {})
    if not ct: e["RX_NOCT"] = "1"
    rows.append(dict(grp=grp, label=label, env=e, ct=ct))
P1 = os.path.join(OZ, "reh_v2_c22000.txt"); P3 = os.path.join(G1S, "R_2_22000.txt")
if "a" in ONLY:
    for pn, pf, one in (("one-zone large", P1, True), ("three-zone", P3, False)):
        qf = variant_file(pf, "a_q_%d" % one, quick=True)
        for cn, prof in (("cone 6", 1), ("cone 04", 0)):
            for ct in (1, 0):
                add("a", "aged x0.75, QUICK gains, %s, %s, CT %s" % (pn, cn, "on" if ct else "off"), qf, prof, dict(RX_PWR_X="0.75", **(Z1 if one else {})), ct)
if "b" in ONLY:
    for pn, pf, one in (("one-zone large", P1, True), ("three-zone", P3, False)):
        for gn, quick in (("nominal gains", False), ("QUICK gains", True)):
            for kx in (2.0, 2.4):
                f = variant_file(pf, "b_%d_%d_%g" % (one, quick, kx), quick=quick, kx=kx)
                add("b", "model hold %.1f times too low, %s, %s, cone 6" % (kx, gn, pn), f, 1, dict(**(Z1 if one else {})))
if "c" in ONLY:
    for pn, pf, one, c, pw in (("one-zone large 44000 J/C", os.path.join(OZ, "reh_v2_c44000.txt"), True, 44000, "0.8"), ("one-zone large 33000 J/C", os.path.join(OZ, "reh_v2_c33000.txt"), True, 33000, "0.8"),
                               ("three-zone 33000 J/C", os.path.join(G1S, "R_2_33000.txt"), False, 33000, "0.7")):
        for gn, quick in (("nominal gains", False), ("QUICK gains", True)):
            f = variant_file(pf, "c_%s_%d_%d" % (c, one, quick), quick=quick)
            add("c", "slow heavily loaded %s at power x%s, %s, cone 6" % (pn, pw, gn), f, 1, dict(RX_PWR_X=pw, **(Z1 if one else {})))
if "d" in ONLY:
    for pn, pf, one in (("one-zone large", P1, True), ("three-zone", P3, False)):
        qf = variant_file(pf, "d_q_%d" % one, quick=True)
        for pw in ("1.0", "0.75"):
            add("d", "calibration offset +20 C, QUICK gains, %s, power x%s, cone 6" % (pn, pw), qf, 1, dict(RX_CAL_OFFSET_C="20", RX_PWR_X=pw, **(Z1 if one else {})))
if "e" in ONLY:
    src = [r for r in csv.DictReader(open(os.path.join(OZ, "fs_weak_fix_s1.csv"))) if r["finshort"] == "yes" and r["ct"] == "1"]
    PID = {"c04h0": 0, "c04h10": 14, "c6h0": 1, "c6h10": 15, "c10h0": 2, "c10h10": 16}
    for r in src:
        add("e", "onezone1a weak grid v%s c%s power x%s %s" % (r["v"], r["ctot"], r["power"], r["prof"]), os.path.join(OZ, "reh_v%s_c%s.txt" % (r["v"], r["ctot"])), PID[r["prof"]], dict(RX_PWR_X=r["power"], **Z1))
if "f" in ONLY:
    add("f", "ownerkiln nom bracket, 3 zones, CT on, cone 6 h10", os.path.join(OK, "rxfile_fire_nom_cton.txt"), 15,
        dict(KILN_OWNERKILN_BRACKET="nom", RX_VARIANT="3", RX_MAX_H="48", RX_KILN_MAX="1355", KILN_TUBE_KILNMAX="1355"))
    add("f", "ownerkiln nom bracket, 3 zones, CT off, cone 6 h10", os.path.join(OK, "rxfile_fire_nom_ctoff.txt"), 15,
        dict(KILN_OWNERKILN_BRACKET="nom", RX_VARIANT="3", RX_MAX_H="48", RX_KILN_MAX="1355", KILN_TUBE_KILNMAX="1355"), ct=0)
def run(exe, row):
    env = dict(os.environ)
    for k in list(env):
        if k.startswith("RX_") or k.startswith("KILN_"): env.pop(k)
    env.update(row["env"])
    cwd = tempfile.mkdtemp(prefix="g1qm4_", dir=SCR)
    try:
        p = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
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
def job(row):
    return row, parse(run(BASE, row)), parse(run(M4, row))
with ThreadPoolExecutor(JOBS) as ex: res = list(ex.map(job, rows))
with open(OUT, "w", newline="") as f:
    w = csv.writer(f); w.writerow(["group", "row", "ct", "dev state", "dev end", "dev cone bot mid top", "dev trips", "M4 state", "M4 end", "M4 cone bot mid top", "M4 probes", "M4 trips", "changed"])
    for row, b, m in res:
        same = (b["state"] == m["state"] and b["end"] == m["end"] and b["cone"] == m["cone"])
        w.writerow([row["grp"], row["label"], "on" if row["ct"] else "off", b["state"], b["end"], b["cone"], b["trips"], m["state"], m["end"], m["cone"], m["probes"], m["trips"], "" if same else "MOVED"])
print("rows", len(res), "moved", sum(1 for _, b, m in res if not (b["state"] == m["state"] and b["end"] == m["end"] and b["cone"] == m["cone"])))
