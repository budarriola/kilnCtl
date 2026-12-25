"""LOWTEMP-FF Q4 price: cone 04 + candle 90 and cone 6 firings through the real executor (sim_realexec), per plant, per variant.
Usage: python run_price.py <rx exe> <outdir> <name> --variants base,A,B [--reps 2] [--workers 3]
Plants (stored gains from an autotune): ownerkiln 3 zones nom with sensors (CT) on / off, 3 zones high bracket (CT on), one zone nom CT on / off (RX_ONEZONE).
Prints mean cone error bot/mid/top, mean end hours, trips, the largest lag (setpoint minus reading, C) in the first 2 h of the firing, and the seconds of ramp lock held in the first segment.
Variants are env switches of lowtemp_ff_candidates.patch.txt."""
import subprocess, sys, os, re, tempfile, csv, argparse
from concurrent.futures import ThreadPoolExecutor
ap = argparse.ArgumentParser(); ap.add_argument("exe"); ap.add_argument("out"); ap.add_argument("name")
ap.add_argument("--variants", default="base"); ap.add_argument("--reps", type=int, default=2); ap.add_argument("--workers", type=int, default=3); ap.add_argument("--plants", default="")
a = ap.parse_args()
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..") + "/"
E3 = {"KILN_OWNERKILN_BRACKET": "nom", "RX_VARIANT": "3", "RX_KILN_MAX": "1355", "KILN_TUBE_KILNMAX": "1355"}
EH = dict(E3, KILN_OWNERKILN_BRACKET="high")
E1 = dict(E3, RX_ONEZONE="1", KILN_ONEZONE="1", KILN_OWNERKILN_ONEZ_TC="mid")
def L(p): return open(R + p).read().splitlines()
def head(l): return [x for x in l if x.startswith(("RXPLANT", "RXZ"))]
def pick(lines, key): return [x for x in lines if x.startswith("RXPROF %s " % key)][0]
ok3 = L("ownerkiln/rows_r6/rxfile_fire_nom_cton.txt"); ok3off = L("ownerkiln/rows_r6/rxfile_fire_nom_ctoff.txt"); okh = L("ownerkiln/rows_r6/rxfile_fire_high_cton.txt")
ok1 = L("ownerkiln/rows_onez/rxfile_fire04_autotune_nom_cton_1z_mid.txt"); ok1off = L("ownerkiln/rows_onez/rxfile_fire04_autotune_nom_ctoff_1z_mid.txt")
c04 = pick(ok1, 14).replace("RXPROF 14", "RXPROF 1"); c6 = pick(ok3, 15).replace("RXPROF 15", "RXPROF 2")
plants = [("3z_nom_cton", head(ok3), E3), ("3z_nom_ctoff", head(ok3off), E3), ("3z_high_cton", head(okh), EH), ("1z_nom_cton", head(ok1), E1), ("1z_nom_ctoff", head(ok1off), E1)]
if a.plants: plants = [p for p in plants if p[0] in a.plants.split(",")]
V = {"base": {}, "A": {"KILN_LT_A_SMIN": "0.45"}, "B": {"KILN_LT_B_MARGIN": "1", "KILN_LT_B_MULT": "1"}, "B250": {"KILN_LT_B_MARGIN": "1", "KILN_LT_B_MULT": "1", "KILN_LT_MAXC": "250"}, "A250": {"KILN_LT_A_SMIN": "0.45", "KILN_LT_MAXC": "250"}}
tmp = tempfile.mkdtemp(prefix="lt_pr_", dir=os.environ.get("LT_SCRATCH"))
def run(j):
    pl, hd, e0, pid, var, rep = j
    pf = os.path.join(tmp, "p_%s_%s_%s_%d.txt" % (pl, pid, var, rep)); tr = pf + ".csv"
    open(pf, "w", newline="\n").write("\n".join(hd + [c04, c6]) + "\n")
    env = dict(os.environ, RX_FILE=pf, RX_PROF=pid, RX_QUIET="1", RX_MAX_H="60", RX_TRACE=tr, RX_SEED=str(rep + 1), RX_START_C="%.1f" % (8.5 + 1.7 * rep), **e0, **V[var])
    o = subprocess.run([a.exe], capture_output=True, text=True, env=env, cwd=tmp).stdout
    m = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([+-][\d.]+) ([+-][\d.]+) ([+-][\d.]+) peakS (\d+) (\d+) (\d+) trips (\d+)", o)
    lag = lock = None
    if os.path.exists(tr):
        rows = list(csv.DictReader(open(tr))); nzc = 1 if pl.startswith("1z") else 3
        first = [r for r in rows if float(r["t"]) <= 7200]
        lag = max(float(r["sp"]) - float(r["m%d" % z]) for r in first for z in range(nzc))
        seg0 = rows[0]["seg"]; lock = 10 * sum(1 for r in rows if r["seg"] == seg0 and r["lock"] == "1")
    trip = re.findall(r"Pico S\d+[^\n]*|TRIP[^\n]*", o)
    return (pl, pid, var, rep, m.groups() if m else None, lag, lock, trip[:1])
jobs = [(pl, h, e, pid, v, r) for (pl, h, e) in plants for pid in "12" for v in a.variants.split(",") for r in range(a.reps)]
with ThreadPoolExecutor(a.workers) as ex: res = list(ex.map(run, jobs))
os.makedirs(a.out, exist_ok=True)
names = {"1": "cone04+candle90", "2": "cone6"}
lines = ["plant,profile,variant,rep,hours,cone_bot,cone_mid,cone_top,peak_bot,peak_mid,peak_top,trips,first2h_max_lag_c,seg0_lock_s,trip_text"]
agg = {}
for pl, pid, var, rep, g, lag, lock, trip in res:
    if g is None: lines.append("%s,%s,%s,%d,NA" % (pl, names[pid], var, rep)); continue
    lines.append("%s,%s,%s,%d,%s,%.1f,%s,%s" % (pl, names[pid], var, rep, ",".join(g), lag, lock, "|".join(trip))); agg.setdefault((pl, pid, var), []).append([float(x) for x in g] + [lag, lock])
open(os.path.join(a.out, a.name + ".csv"), "w", newline="\n").write("\n".join(lines) + "\n")
for (pl, pid, var), v in agg.items():
    n = len(v); m = [sum(x[i] for x in v) / n for i in range(len(v[0]))]
    print("%s %s %s: cone %+.2f %+.2f %+.2f  %dh%02dm  trips %d  lag2h %.1f  lock0 %.0fs (n=%d)" % (pl, names[pid], var, m[1], m[2], m[3], int(m[0]), int(round((m[0] % 1) * 60)), sum(x[7] for x in v), m[-2], m[-1], n))
