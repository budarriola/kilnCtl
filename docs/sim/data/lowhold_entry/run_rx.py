"""LOWHOLD-ENTRY: low-hold rows through the REAL executor (sim_realexec, RX_FILE + a one-segment RXPROF) on a stored-gains owner plant.
Usage: python run_rx.py <rx exe> <plant file> <prof idx unused> <outdir> <name> [--minon 10000,2000,1000] [--levels 90,120] [--rates 60,150] [--env K=V ...] [--hold 7200] [--ease C:RATE]
The plant file carries the RXPLANT / RXZ lines (docs/sim/data/ownerkiln/rows_r6/rxfile_fire_nom_cton.txt = ownerkiln nom, stored gains of the default-level autotune;
docs/sim/data/g1slow_plants/R_0_22000.txt = owner stock tube plant, variant 0). The one-segment profile line is appended to a copy of it.
Writes <outdir>/<name>.csv: per row the worst zone's entry overshoot (highest reading in the first 1200 s after the setpoint arrives), peak time, undershoot (lowest reading in the first hour),
mean and peak-to-peak over the last hour of the hold, and the arrival second."""
import subprocess, sys, os, itertools, argparse, csv, tempfile
from concurrent.futures import ThreadPoolExecutor
ap = argparse.ArgumentParser()
ap.add_argument("exe"); ap.add_argument("plant"); ap.add_argument("out"); ap.add_argument("name")
ap.add_argument("--minon", default="10000"); ap.add_argument("--levels", default="90,120"); ap.add_argument("--rates", default="60,150")
ap.add_argument("--env", action="append", default=[]); ap.add_argument("--hold", default="7200"); ap.add_argument("--ease", default="")
ap.add_argument("--workers", type=int, default=6); ap.add_argument("--seeds", default="")
a = ap.parse_args()
extra = dict(e.split("=", 1) for e in a.env)
src = [l for l in open(a.plant) if l.startswith(("RXPLANT", "RXZ"))]
nzones = sum(1 for l in src if l.startswith("RXZ"))
tmp = tempfile.mkdtemp(prefix="lhe_rx_", dir=os.environ.get("LHE_SCRATCH", None))

def run(job):
    lvl, rate, m, seed = job
    tag = f"{lvl}_{rate}_{m}_{seed or 0}"
    pf = os.path.join(tmp, f"plant_{tag}.txt"); tr = os.path.join(tmp, f"tr_{tag}.csv")
    segs = f"{rate} {lvl} {a.hold}"
    n = 1
    if a.ease:
        c, r = a.ease.split(":"); segs = f"{rate} {float(lvl)-float(c)} 0 {r} {lvl} {a.hold}"; n = 2
    with open(pf, "w", newline="\n") as f:
        f.writelines(src)
        f.write(f"RXPROF 1 cone 29 xc 29 lpc 0.604096545 planf 1.0 n {n} | {segs} | hold {lvl}\n")
    env = dict(os.environ, RX_FILE=pf, RX_PROF="1", RX_TRACE=tr, RX_QUIET="1", RX_MAX_H="6", KILN_LHM_MINON_MS=str(m), **extra)
    if seed: env["RX_SEED"] = str(seed)
    r = subprocess.run([a.exe], capture_output=True, text=True, env=env, cwd=tmp)
    rows = list(csv.DictReader(open(tr))) if os.path.exists(tr) else []
    if not rows: return [str(lvl), str(rate), str(m), "NA"]
    lv = float(lvl)
    t = [float(x["t"]) for x in rows]; sp = [float(x["sp"]) for x in rows]
    ia = next((i for i, s in enumerate(sp) if s >= lv - 0.01), None)
    if ia is None: return [str(lvl), str(rate), str(m), "NOARR"]
    best = None
    for z in range(nzones):
        mz = [float(x["m%d" % z]) for x in rows]
        ent = [(mz[i] - lv, t[i] - t[ia]) for i in range(ia, len(rows)) if t[i] - t[ia] <= 1200]
        pk = max(ent)
        und = min(mz[i] - lv for i in range(ia, len(rows)) if t[i] - t[ia] <= 3600)
        last = [mz[i] for i in range(len(rows)) if t[i] >= t[-1] - 3600]
        mean = sum(last) / len(last) - lv
        cur = (pk[0], z, pk[1], und, mean, max(last) - min(last))
        if best is None or cur[0] > best[0]: best = cur
    return [str(lvl), str(rate), str(m), f"{best[0]:.2f}", str(best[1]), f"{best[2]:.0f}", f"{best[3]:.2f}", f"{best[4]:.2f}", f"{best[5]:.2f}", f"{t[ia]:.0f}", f"{t[-1]:.0f}"]

seeds = [int(s) for s in a.seeds.split(",")] if a.seeds else [0]
jobs = list(itertools.product(a.levels.split(","), a.rates.split(","), a.minon.split(","), seeds))
with ThreadPoolExecutor(a.workers) as ex: res = list(ex.map(run, jobs))
os.makedirs(a.out, exist_ok=True)
with open(os.path.join(a.out, a.name + ".csv"), "w", newline="\n") as f:
    f.write("level_c,rate_c_h,minon_ms,entry_ovs_read,worst_zone,peak_dt_s,undershoot_first_hour,steady_mean_minus_level,steady_p2p,t_arr_s,t_end_s\n")
    for r in res: f.write(",".join(r) + "\n")
print(len(res), "rows")
