#!/usr/bin/env python
"""HWINDOW-G3: window x plant x profile rows on sim_realexec (parallel). usage:
  hwg3_run.py <sim_realexec.exe> <out.csv> --plants nom,x3,oz --windows 30000,60000 [--env K=V ...] [--tag s] [--fault weld --fault-at 600 --fault-zone 2 --profiles 15]
Plants (docs/sim/data): nom = g1slow_plants R_{0,1,2}_22000 (nominal, fast, slow), x3 = R_v_33000 + RX_CTOT_X=2 (3x thermal mass study plant),
 oz = ONEZONE large kiln (onezone/reh_v{0,2}_c{22000,33000,44000}.txt, RX_ONEZONE=1; profiles as the 3-zone rows).
Profiles 0/1/2 = cone 04/6/10 hold 0; 14/15/16 = hold 10 min. Sets HW_WIN_MS per row. G3DBG=2 is set when --g3dbg: the guard 3 CT-path ticks (commanded duty 0, relay on) give the overshoot."""
import os, re, subprocess, sys, csv, tempfile, shutil, argparse, statistics
from concurrent.futures import ThreadPoolExecutor
ap = argparse.ArgumentParser()
ap.add_argument("exe"); ap.add_argument("out")
ap.add_argument("--plants", default="nom"); ap.add_argument("--windows", default="60000")
ap.add_argument("--profiles", default="0,1,2,14,15,16"); ap.add_argument("--env", nargs="*", default=[])
ap.add_argument("--tag", default=""); ap.add_argument("--g3dbg", action="store_true"); ap.add_argument("--jobs", type=int, default=10)
ap.add_argument("--fault", default=""); ap.add_argument("--fault-at", default="600"); ap.add_argument("--fault-zone", default="2")
ap.add_argument("--minon", default="")
a = ap.parse_args()
HERE = os.path.dirname(os.path.abspath(__file__)); D = os.path.join(HERE, "..")
PN = {0: "C04H0", 1: "C6H0", 2: "C10H0", 14: "C04H10", 15: "C6H10", 16: "C10H10"}
def plants():
    for p in a.plants.split(","):
        if p == "nom":
            for v in (0, 1, 2): yield "nom_v%d" % v, os.path.join(D, "g1slow_plants", "R_%d_22000.txt" % v), {}
        if p == "x3":
            for v in (0, 1, 2): yield "x3_v%d" % v, os.path.join(D, "g1slow_plants", "R_%d_33000.txt" % v), {"RX_CTOT_X": "2"}
        if p == "oz":
            for v, c in ((0, 22000), (0, 33000), (0, 44000), (2, 22000), (2, 33000), (2, 44000)):
                yield "oz_v%d_c%d" % (v, c), os.path.join(D, "onezone", "reh_v%d_c%d.txt" % (v, c)), {"RX_ONEZONE": "1"}
def job_list():
    for w in a.windows.split(","):
        for name, f, e in plants():
            for p in (int(x) for x in a.profiles.split(",")):
                yield w, name, f, e, p
def run(j):
    w, name, f, e, p = j
    env = dict(os.environ, HW_WIN_MS=w, RX_MAX_RAMP="1000", RX_FILE=os.path.abspath(f), RX_PROF=str(p), RX_QUIET="1")
    env.pop("HW_MINON_MS", None)
    if a.minon: env["HW_MINON_MS"] = a.minon
    env.update(e)
    for kv in a.env: k, v = kv.split("=", 1); env[k] = v
    if a.g3dbg: env["G3DBG"] = "2"
    if a.fault: env.update(RX_FAULT=a.fault, RX_FAULT_AT=a.fault_at, RX_FAULT_ZONE=a.fault_zone)
    cwd = tempfile.mkdtemp(prefix="hwg3_")
    try:
        t = subprocess.run([a.exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000).stdout
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    return j, t
def parse(j, t):
    w, name, f, e, p = j
    r = dict(tag=a.tag, window_ms=w, plant=name, profile=PN[p])
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r["end"] = ("done" if m.group(3) == "1" else "fault" if m.group(4) == "1" else "capped") if m else "norow"
    r["end_s"] = m.group(1) if m else ""
    m = re.search(r"^RESULT .*? hours (\S+) cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+) trips (\d+)", t, re.M)
    if m: r.update(hours=m.group(1), cone_bot=m.group(2), cone_mid=m.group(3), cone_top=m.group(4), peakS=max(float(m.group(i)) for i in (5, 6, 7)), trips=m.group(8))
    tr = re.findall(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+\S*)", t, re.M)
    r["first_trip"] = ("%s s z%s %s" % (tr[0][0], tr[0][2], tr[0][3])) if tr else ""
    m = re.search(r"FAULT injected at (\d+) s", t)
    r["injected_s"] = m.group(1) if m else ""
    if tr and m: r["detect_s"] = int(tr[0][0]) - int(m.group(1))
    z = []
    for l in t.splitlines():
        mm = re.match(r"HWSTAT zone (\d) ons (\S+) on_s (\S+) mean_pulse_s (\S+) max_pulse_s (\S+) cmd_duty_s (\S+) delivered_s (\S+) ripple_rms_S (\S+) max_S (\S+) ripple_rms_E (\S+) max_E (\S+) run_s (\S+) hold_rms_S (\S+) hold_max_S (\S+) hold_rms_E (\S+) hold_n (\S+)", l)
        if mm: z.append([float(x) for x in mm.groups()[1:]])
    if z:
        r["ons_mean"] = "%.0f" % (sum(x[0] for x in z) / len(z))
        cmd = sum(x[4] for x in z); dl = sum(x[5] for x in z)
        r["deliv_over_cmd"] = "%.3f" % (dl / cmd) if cmd > 0 else ""
        r["hold_S_rms"] = "%.3f" % (sum(x[11] for x in z) / len(z)); r["hold_S_max"] = "%.2f" % max(x[12] for x in z)
        r["ripple_S_rms"] = "%.3f" % (sum(x[6] for x in z) / len(z))
    if a.g3dbg:
        ov = []; n = 0
        for l in t.splitlines():
            mm = re.match(r"G3DBG z(\d) .* meas (\S+) sp (\S+) ", l)
            if mm: ov.append(float(mm.group(2)) - float(mm.group(3)))
        r["g3_ct_ticks"] = len(ov); r["max_overshoot_c"] = "%.1f" % max(ov) if ov else ""
        mm = re.findall(r"off_el_s (\d+) ct_weld_s", t); r["max_off_el_s"] = max(int(x) for x in mm) if mm else ""
        mm = re.findall(r"relay_on 1 on_ms_win (\d+)", t)
    return r
rows = []
with ThreadPoolExecutor(a.jobs) as ex:
    for j, t in ex.map(run, list(job_list())):
        rows.append(parse(j, t))
keys = []
for r in rows:
    for k in r:
        if k not in keys: keys.append(k)
with open(a.out, "w", newline="") as fh:
    wr = csv.DictWriter(fh, keys); wr.writeheader(); wr.writerows(rows)
for w in a.windows.split(","):
    rr = [r for r in rows if r["window_ms"] == w]
    bad = [r for r in rr if r["end"] != "done"]
    print("W %s s: failed %d/%d  %s" % (int(w) // 1000, len(bad), len(rr), "; ".join(sorted(set(r["first_trip"].split(" ", 2)[-1] for r in bad)))))
