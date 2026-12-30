#!/usr/bin/env python
"""G1QUICK-M4 round 4, evidence 4: faults injected 5 min and 30 min after a probe ended alive (row b: model hold 2.0 times too low, QUICK gains, one-zone large, cone 6), dev against now.
usage: g1q_m4_r4_inject.py <dev sim_realexec.exe> <now sim_realexec.exe> <out_csv> <scratch_dir> <probe_end_s> [<probe_end_s> ...]
Faults (RX_FAULT, injected at RX_FAULT_T on zone 0): frozen thermocouple, dead element, k4 (all heat lost). Columns: fault, injection second, end state, trip second, guard, true temperature at the trip."""
import os, re, sys, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
DEV, NOW, OUT, SCR = [os.path.abspath(a) for a in sys.argv[1:5]]
ENDS = [int(a) for a in sys.argv[5:]]
D = os.path.dirname(os.path.abspath(__file__))
SIM = os.path.abspath(os.path.join(D, "..", ".."))
os.makedirs(SCR, exist_ok=True)
QKP, QTI = 0.0101, 4896.0
def variant_file(src, tag, kx):
    dst = os.path.join(SCR, tag + ".txt"); out = []
    for ln in open(src):
        if ln.startswith("RXZ "):
            ln = re.sub(r" kp \S+", " kp %g" % QKP, ln); ln = re.sub(r" ki \S+", " ki %g" % (QKP / QTI), ln)
            ln = re.sub(r" k (\S+)", lambda m: " k %g" % (float(m.group(1)) * kx), ln, count=1)
        out.append(ln)
    open(dst, "w").write("".join(out)); return dst
KX = float(os.environ.get("G1Q_KX", "2.0"))  # model hold K scale: 2.0 or 2.4 times too low
PF = variant_file(os.path.join(SIM, "onezone", "reh_v2_c22000.txt"), "inj_b%d" % round(KX * 10), KX)
Z1 = dict(RX_ONEZONE="1", RX_J7SRC="1", RX_J7_SHADOW="1", RX_J7_BIAS="0.4", RX_CT_ENV="1")
def run(exe, fault, at):
    env = {k: v for k, v in os.environ.items() if not (k.startswith("RX_") or k.startswith("KILN_"))}
    env.update(RX_FILE=PF, RX_PROF="1", RX_QUIET="1", RX_FAULT=fault, RX_FAULT_T=str(at), RX_FAULT_ZONE="0", **Z1)
    cwd = tempfile.mkdtemp(prefix="g1qm4i_", dir=SCR)
    try: p = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return p.stdout + p.stderr
def parse(t):
    r = dict(state="no result", trip="", guard="", true="", end="")
    m = re.search(r"^ROW .*? end of run (\d+) s = .*?finished (\d) faulted (\d)", t, re.M)
    if m: r["end"] = m.group(1); r["state"] = "FAULT" if m.group(3) == "1" else ("finished" if m.group(2) == "1" else "unfinished")
    m = re.search(r"^TRIP .*? t=(\d+) s .*? zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+[^:]*)(.*)$", t, re.M)
    if m:
        r["trip"], r["guard"] = m.group(1), m.group(3)
        tm = re.search(r"true[^0-9-]*(-?\d+\.?\d*)", m.group(4)); r["true"] = tm.group(1) if tm else ""
    return r, t
jobs = [(f, e + d) for e in ENDS for d in [int(x) for x in os.environ.get("G1Q_OFFS", "300,1800").split(",")] for f in ("frozen", "dead", "k4")]
def job(j):
    f, at = j
    return j, parse(run(DEV, f, at)), parse(run(NOW, f, at))
with ThreadPoolExecutor(3) as ex: res = list(ex.map(job, jobs))
with open(OUT, "w", newline="") as fh:
    w = csv.writer(fh); w.writerow(["fault", "inject_s", "dev state", "dev trip s", "dev guard", "dev true C", "now state", "now trip s", "now guard", "now true C"])
    for (f, at), (b, _), (n, _) in res: w.writerow([f, at, b["state"], b["trip"], b["guard"], b["true"], n["state"], n["trip"], n["guard"], n["true"]])
for (f, at), (b, tb), (n, tn) in res[:1]: print(tb[-1500:])
print("rows", len(res))
