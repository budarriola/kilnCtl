"""LOWHOLD-ENTRY: low-hold rows through the REAL executor (sim_realexec, RX_FILE + a one-segment RXPROF).
Usage: python run_rx.py <rx exe> <plant file> <outdir> <name> [--levels 90,120] [--rates 60,150] [--reps 5] [--minon 10000]
         [--variants base,r1a,r1b,r2] [--env K=V ...] [--hold 7200] [--amb 8.5] [--workers 6]
The plant file carries the RXPLANT / RXZ lines (docs/sim/data/ownerkiln/rows_r6/rxfile_fire_nom_cton.txt = ownerkiln nom, 3 zones, stored gains;
docs/sim/data/ownerkiln/rows_onez/rxfile_fire04_autotune_nom_cton_1z_mid.txt = one zone; docs/sim/data/g1slow_plants/R_0_22000.txt = owner stock tube plant).
The one-segment profile line is appended to a copy of it. Replicate i (0-based) = RX_SEED i+1 and RX_START_C amb + 1.7 i (sensor noise and the phase of the heater window).
Variants (scratch switches of docs/sim/data/lowhold_entry/entry_remedies_R1_R2_R3_scratch.patch.txt): base, r1a (ease last 10 C at 30 C/h), r1b (ease last 5 C at 15 C/h), r2 (integral bleed at the corner, keep 0).
Per row: worst-zone peak of the reading over the level in the first 1200 s after the setpoint arrives, hottest true section in the same window, whether the reading / a true section reached 100 C
in the first 1200 s and in the whole hold, the arrival second. Writes <outdir>/<name>.csv and prints a summary (mean / worst per level, rate, variant)."""
import subprocess, sys, os, itertools, argparse, csv, tempfile
from concurrent.futures import ThreadPoolExecutor
ap = argparse.ArgumentParser()
ap.add_argument("exe"); ap.add_argument("plant"); ap.add_argument("out"); ap.add_argument("name")
ap.add_argument("--minon", default="10000"); ap.add_argument("--levels", default="90,120"); ap.add_argument("--rates", default="60,150")
ap.add_argument("--variants", default="base"); ap.add_argument("--reps", type=int, default=5); ap.add_argument("--amb", type=float, default=8.5)
ap.add_argument("--env", action="append", default=[]); ap.add_argument("--hold", default="7200"); ap.add_argument("--workers", type=int, default=6)
a = ap.parse_args()
VAR = {"base": {}, "r1a": {"KILN_LHE_R1_C": "10", "KILN_LHE_R1_RATE": "30"}, "r1b": {"KILN_LHE_R1_C": "5", "KILN_LHE_R1_RATE": "15"}, "r2": {"KILN_LHE_R2_KEEP": "0", "KILN_LHE_R2_MAXC": "250"}}
extra = dict(e.split("=", 1) for e in a.env)
src = [l for l in open(a.plant) if l.startswith(("RXPLANT", "RXZ"))]
nzones = sum(1 for l in src if l.startswith("RXZ"))
tmp = tempfile.mkdtemp(prefix="lhe_rx_", dir=os.environ.get("LHE_SCRATCH", None))

def run(job):
    lvl, rate, var, m, rep = job
    tag = f"{lvl}_{rate}_{var}_{m}_{rep}"
    pf = os.path.join(tmp, f"plant_{tag}.txt"); tr = os.path.join(tmp, f"tr_{tag}.csv")
    with open(pf, "w", newline="\n") as f:
        f.writelines(src)
        f.write(f"RXPROF 1 cone 29 xc 29 lpc 0.604096545 planf 1.0 n 1 | {rate} {lvl} {a.hold} | hold {lvl}\n")
    env = dict(os.environ, RX_FILE=pf, RX_PROF="1", RX_TRACE=tr, RX_QUIET="1", RX_MAX_H="6", KILN_LHM_MINON_MS=str(m),
               RX_SEED=str(rep + 1), RX_START_C=f"{a.amb + 1.7 * rep:.1f}", **VAR[var], **extra)
    subprocess.run([a.exe], capture_output=True, text=True, env=env, cwd=tmp)
    rows = list(csv.DictReader(open(tr))) if os.path.exists(tr) else []
    head = [lvl, rate, var, m, rep]
    if not rows: return head + ["NA"]
    lv = float(lvl)
    t = [float(x["t"]) for x in rows]; sp = [float(x["sp"]) for x in rows]
    ia = next((i for i, s in enumerate(sp) if s >= lv - 0.01), None)
    if ia is None: return head + ["NOARR"]
    zp = max(max(float(x["m%d" % z]) for x, tt in zip(rows[ia:], t[ia:]) if tt - t[ia] <= 1200) for z in range(nzones))
    zp_all = max(max(float(x["m%d" % z]) for x in rows[ia:]) for z in range(nzones))
    sp1 = max(max(float(x["s%d" % z]) for x, tt in zip(rows[ia:], t[ia:]) if tt - t[ia] <= 1200) for z in range(3))
    sp_all = max(max(float(x["s%d" % z]) for x in rows[ia:]) for z in range(3))
    last = [i for i in range(len(rows)) if t[i] >= t[-1] - 3600]
    st_r = max(max(float(rows[i]["m%d" % z]) for i in last) for z in range(nzones)); st_s = max(max(float(rows[i]["s%d" % z]) for i in last) for z in range(3))
    ramp = max(max(float(rows[i]["m%d" % z]) - sp[i] for i in range(ia)) for z in range(nzones))
    return head + [f"{zp - lv:.2f}", f"{sp1 - lv:.2f}", int(zp >= 100), int(sp1 >= 100), int(zp_all >= 100), int(sp_all >= 100), f"{t[ia]:.0f}", f"{st_r - lv:.2f}", f"{st_s - lv:.2f}", f"{ramp:.2f}"]

jobs = list(itertools.product(a.levels.split(","), a.rates.split(","), a.variants.split(","), a.minon.split(","), range(a.reps)))
with ThreadPoolExecutor(a.workers) as ex: res = list(ex.map(run, jobs))
os.makedirs(a.out, exist_ok=True)
with open(os.path.join(a.out, a.name + ".csv"), "w", newline="\n") as f:
    f.write("level_c,rate_c_h,variant,minon_ms,rep,read_peak_over_level_20min,true_section_peak_over_level_20min,read_ge100_20min,section_ge100_20min,read_ge100_hold,section_ge100_hold,t_arr_s,steady_read_peak_over_level_last_hour,steady_section_peak_over_level_last_hour,ramp_read_over_setpoint_max\n")
    for r in res: f.write(",".join(str(x) for x in r) + "\n")
groups = {}
for r in res:
    if len(r) < 15: print("row failed:", r); continue
    groups.setdefault((r[0], r[1], r[2], r[3]), []).append(r)
print("level rate variant minon : mean/worst read peak, mean/worst true-section peak, n read>=100 (20min,hold), n section>=100 (20min,hold), mean arrival s, of reps ; last-hour mean read/section peak, mean ramp read-over-setpoint")
for k, g in groups.items():
    rp = [float(x[5]) for x in g]; sp_ = [float(x[6]) for x in g]
    print(" ".join(k), ": %.2f/%.2f  %.2f/%.2f  %d,%d %d,%d  %.0f of %d ; %.2f/%.2f  %.2f" % (sum(rp) / len(rp), max(rp), sum(sp_) / len(sp_), max(sp_), sum(int(x[7]) for x in g), sum(int(x[9]) for x in g), sum(int(x[8]) for x in g), sum(int(x[10]) for x in g), sum(float(x[11]) for x in g) / len(g), len(g), sum(float(x[12]) for x in g) / len(g), sum(float(x[13]) for x in g) / len(g), sum(float(x[14]) for x in g) / len(g)))
