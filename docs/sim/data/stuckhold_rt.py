#!/usr/bin/env python3
"""stuckhold study: PROTOTYPE of the response 'ride through that zone from the moment of detection' (harness-only switch RX_RT_AT / RX_RT_ZONE, not production).
For every hit of the chosen candidates in <cand.csv> the row is fired again with the zone forced into ride-through (latched) at the detection second, and the
cones and peaks are compared with the same row without it. Hits on must-fire rows show what the response saves; hits on must-not-fire rows show what a
false positive costs. Usage: stuckhold_rt.py <exe> <cand.csv> <runs_dir_for_baselines> <out.csv> <cand> [cand ...]"""
import csv, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from stuckhold_run import rows

exe, candcsv, runs, out = sys.argv[1:5]
wanted = sys.argv[5:]
ENV = {}
for st in ("stuck", "stuckdelay", "matrix", "grid", "weak", "weakother", "drop", "stuckclean", "weakhold"):
    for n, e in rows(st): ENV[n] = e
hits = [r for r in csv.DictReader(open(candcsv)) if r["cand"] in wanted]

def base(row, st):
    p = os.path.join(runs, st, "summary_%s.csv" % st)
    for r in csv.DictReader(open(p)):
        if r["name"] == row: return r
    return None

def one(h):
    env = dict(os.environ); env.update(ENV[h["row"]])
    env["RX_RT_AT"] = h["t_det_s"]; env["RX_RT_ZONE"] = h["zone"]
    r = subprocess.run([exe], env=env, capture_output=True, text=True, errors="replace")
    o = r.stdout
    m = re.search(r"^RESULT .* cone_bot_mid_top ([-+0-9.]+) ([-+0-9.]+) ([-+0-9.]+) peakS (\d+) (\d+) (\d+) trips (\d+)", o, re.M)
    f = re.search(r"^ROW .*?end of run (\d+) s .*finished (\d) faulted (\d)", o, re.M)
    e = re.search(r"^RT_FORCED at (\d+) s zone (\d) entered (\d)", o, re.M)
    t = re.search(r"^TRIP \S.*? t=(\d+) s .*?zone (-?\d+) guard (\d+) \(([^)]*)\) RUN-FAULT", o, re.M)
    b = base(h["row"], h["set"])
    return dict(cand=h["cand"], set=h["set"], row=h["row"], zone=h["zone"], t_det_s=h["t_det_s"], entered=e.group(3) if e else "",
                base_cone="%s %s %s" % (b["cone0"], b["cone1"], b["cone2"]) if b else "", rt_cone=" ".join(m.group(i) for i in (1, 2, 3)) if m else "",
                base_peak="%s %s %s" % (b["peak0"], b["peak1"], b["peak2"]) if b else "", rt_peak=" ".join(m.group(i) for i in (4, 5, 6)) if m else "",
                base_end="%s/%s/%s" % (b["end_s"], b["finished"], b["faulted"]) if b else "", rt_end="%s/%s/%s" % f.groups() if f else "",
                base_trip=b["trip"] if b else "", rt_trip=("t=%s z%s g%s %s" % t.groups()) if t else "")

with ThreadPoolExecutor(8) as ex:
    res = list(ex.map(one, hits))
with open(out, "w", newline="\n") as fh:
    w = csv.DictWriter(fh, list(res[0].keys()), lineterminator="\n"); w.writeheader(); w.writerows(res)
print(len(res), "rows")
