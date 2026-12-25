"""LOWHOLD-ENTRY: run sim_lowhold_entry.exe rows in parallel.
Usage: python run_entry.py <exe> <outdir> <name> [workers] [--env K=V ...] [--minon 0,10000] [--plants a,b] [--levels 90,120,200] [--rates 60,150] [--hold 7200]
Writes <outdir>/<name>.csv: the 'hold,' line fields then the 'attr,' fields (key,value pairs flattened)."""
import subprocess, sys, os, itertools, argparse
from concurrent.futures import ThreadPoolExecutor
ap = argparse.ArgumentParser()
ap.add_argument("exe"); ap.add_argument("out"); ap.add_argument("name")
ap.add_argument("--workers", type=int, default=8)
ap.add_argument("--env", action="append", default=[])
ap.add_argument("--minon", default="0,10000")
ap.add_argument("--plants", default="small20,size1h1z,size90min3z,own_bare,own_tube,one_x1")
ap.add_argument("--levels", default="90,120,200")
ap.add_argument("--rates", default="60,150")
ap.add_argument("--hold", default="7200")
a = ap.parse_args()
extra = dict(e.split("=", 1) for e in a.env)

def run(job):
    p, lvl, rate, m = job
    env = dict(os.environ, KILN_LHM_MINON_MS=str(m), LHE_ATTR="1", **extra)
    r = subprocess.run([a.exe, "hold", p, lvl, rate, a.hold], capture_output=True, text=True, env=env)
    hold = [l for l in r.stdout.splitlines() if l.startswith("hold,")]
    attr = [l for l in r.stdout.splitlines() if l.startswith("attr,")]
    attr2 = [l for l in r.stdout.splitlines() if l.startswith("attr2,")]
    if not hold or not attr or not attr2:
        return None
    h = hold[0].split(",")
    t = attr[0].split(",")
    kv = t[6:] + attr2[0].split(",")[6:]  # after plant,level,rate,minon,zone -> key,value...
    return job, h, t[5], dict(zip(kv[0::2], kv[1::2]))

jobs = list(itertools.product(a.plants.split(","), a.levels.split(","), a.rates.split(","), a.minon.split(",")))
with ThreadPoolExecutor(a.workers) as ex:
    res = [r for r in ex.map(run, jobs) if r]
os.makedirs(a.out, exist_ok=True)
keys = ["t_arr_s", "rd_arr-sp", "el_arr-sp", "P_arr", "I_arr", "Fh_arr", "Fc_arr", "du_arr", "I_steady", "Fh_steady", "peak_over", "peak_dt_s", "el_at_peak-level", "I_at_peak", "du_pre600", "du_post600", "rl_pre600", "rl_post600", "min_first_hour-level", "smooth_peak_over", "smooth_peak_dt_s", "ripple_peak_entry", "ripple_peak_steady", "smooth_min_first_hour"]
with open(os.path.join(a.out, a.name + ".csv"), "w", newline="\n") as f:
    f.write("plant,level_c,rate_c_h,minon_ms,gains,worst_zone,entry_ovs_read,peak_read,trough_read,mean_read,steady_p2p," + ",".join(keys) + "\n")
    for job, h, z, d in res:
        f.write(",".join([job[0], job[1], job[2], job[3], h[2], z, h[14], h[9], h[10], h[8], h[18]] + [d.get(k, "") for k in keys]) + "\n")
print(len(res), "of", len(jobs), "rows")
