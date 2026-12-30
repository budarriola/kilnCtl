"""LOWHOLD-MINON: run the hold and firing matrices of sim_lowhold_minon.exe in parallel, write hold_matrix.csv / fire_matrix.csv.
Usage: python run_matrix.py <exe> <outdir> [workers]
The exe must be built with the scratch heater_output.c patch (KILN_LHM_MINON_MS = effective minimum on-time in ms, 0 = exact)."""
import subprocess, sys, os, itertools
from concurrent.futures import ThreadPoolExecutor
exe, out = sys.argv[1], sys.argv[2]
workers = int(sys.argv[3]) if len(sys.argv) > 3 else 6
MINON = [10000, 5000, 2000, 1000, 0]
HOLD_PLANTS = ["small20", "size1h1z", "one_x1", "one_x2", "size90min3z", "own_bare", "own_tube", "ownerkiln"]
FIRE_PLANTS = ["small20", "size1h1z", "one_x1", "size90min3z", "own_bare", "own_tube", "ownerkiln"]

def run(args, m):
    env = dict(os.environ, KILN_LHM_MINON_MS=str(m))
    r = subprocess.run([exe] + args, capture_output=True, text=True, env=env)
    line = [l for l in r.stdout.splitlines() if l.startswith(("hold,", "fire,"))]
    return line[0] if line else f"ERR,{' '.join(args)},{m},{r.returncode},{r.stderr.strip()[:80]}"

jobs = []
for p, lvl, rate, m in itertools.product(HOLD_PLANTS, [90, 120, 200], [60, 150], MINON):
    jobs.append((["hold", p, str(lvl), str(rate), "7200"], m))
for p, c, m in itertools.product(FIRE_PLANTS, ["cone04", "cone04c", "cone6"], MINON):
    jobs.append((["fire", p, c], m))
with ThreadPoolExecutor(workers) as ex:
    res = list(ex.map(lambda j: run(*j), jobs))
os.makedirs(out, exist_ok=True)
hdr_h = "mode,plant,gains,level_c,rate_c_h,minon_ms,nz,hold_s,mean_read,peak_read,trough_read,mean_true,peak_true,trough_true,entry_ovs_read,entry_ovs_true,ops_per_h_zone,steady_mean_read,steady_p2p_read,end_s"
hdr_f = "mode,plant,gains,cone,x,minon_ms,nz,total_s,cone_off_mean,cone_off_worst,ops_per_zone_mean,ops_z0,ops_z1,ops_z2,timed_out,relay_cycles,note,x1,x2,x3"
with open(os.path.join(out, "hold_matrix.csv"), "w", newline="\n") as f:
    f.write(hdr_h + "\n"); f.writelines(l + "\n" for l in res if l.startswith("hold,") or l.startswith("ERR,hold"))
with open(os.path.join(out, "fire_matrix.csv"), "w", newline="\n") as f:
    f.write(hdr_f + "\n"); f.writelines(l + "\n" for l in res if l.startswith("fire,") or l.startswith("ERR,fire"))
print(len(res), "runs;", sum(l.startswith("ERR") for l in res), "errors")
