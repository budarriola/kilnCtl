"""LOWHOLD-ENTRY ideal early cut-off scan (exact heater): for each row force every relay off in [t_arr - a, t_arr + b) (the sfe pause switch) and report the smoothed peak over
the level in the first 1200 s of the hold, the smoothed undershoot in the first hour and the reading peak. Usage: python scan_cutoff.py <exe> <outdir>"""
import subprocess, sys, os, csv, itertools
from concurrent.futures import ThreadPoolExecutor
exe, out = sys.argv[1], sys.argv[2]
base = {(r["plant"], r["level_c"], r["rate_c_h"], r["minon_ms"]): r for r in csv.DictReader(open(os.path.join(out, "base.csv")))}
ROWS = [("own_tube", "90", "150"), ("own_tube", "120", "60"), ("one_x1", "90", "150"), ("one_x1", "120", "150"), ("own_bare", "90", "60"), ("own_bare", "90", "150"), ("own_bare", "200", "150"),
        ("small20", "90", "150"), ("size1h1z", "90", "150"), ("size90min3z", "120", "150")]
A = [0, 120, 300, 600, 900, 1500]
B = [60, 180, 420, 900, 1500]
def run(j):
    (p, l, r), a, b = j
    t0 = int(base[(p, l, r, "0")]["t_arr_s"])
    env = dict(os.environ, KILN_LHM_MINON_MS="0", LHE_ATTR="1", LHE_PAUSE0_S=str(max(0, t0 - a)), LHE_PAUSE1_S=str(t0 + b))
    o = subprocess.run([exe, "hold", p, l, r, "7200"], capture_output=True, text=True, env=env).stdout.splitlines()
    at = [x for x in o if x.startswith("attr,")][0].split(",")[6:]; a2 = [x for x in o if x.startswith("attr2,")][0].split(",")[6:]
    d = dict(zip(at[0::2], at[1::2])); d.update(dict(zip(a2[0::2], a2[1::2])))
    return [p, l, r, a, b, d["smooth_peak_over"], d["smooth_min_first_hour"], d["peak_over"], d["min_first_hour-level"]]
jobs = list(itertools.product(ROWS, A, B))
with ThreadPoolExecutor(8) as ex: res = list(ex.map(run, jobs))
with open(os.path.join(out, "cutoff_scan.csv"), "w", newline="\n") as f:
    f.write("plant,level_c,rate_c_h,cut_before_arrival_s,cut_after_arrival_s,smooth_peak_over,smooth_min_first_hour,reading_peak_over,reading_min_first_hour\n")
    for x in res: f.write(",".join(map(str, x)) + "\n")
print(len(res), "rows")
