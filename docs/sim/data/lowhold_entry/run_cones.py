"""LOWHOLD-ENTRY side effects: cone 04 with a candle hold, plain cone 04 (no low hold) and cone 6 through sim_realexec, with and without R1 / R2.
Usage: python run_cones.py <rx exe> <outdir>   (plants and env as in run_rx.py; 3 replicates by RX_SEED / RX_START_C). Prints one line per plant, profile, variant: mean cone error bot/mid/top, mean peak, end time (h min)."""
import subprocess, sys, os, re, tempfile, itertools
from concurrent.futures import ThreadPoolExecutor
exe, out = sys.argv[1], sys.argv[2]
R = "docs/sim/data/"
E3 = {"KILN_OWNERKILN_BRACKET": "nom", "RX_VARIANT": "3", "RX_KILN_MAX": "1355", "KILN_TUBE_KILNMAX": "1355"}
E1 = dict(E3, RX_ONEZONE="1", KILN_ONEZONE="1", KILN_OWNERKILN_ONEZ_TC="mid")
ok3 = open(R + "ownerkiln/rows_r6/rxfile_fire_nom_cton.txt").read().splitlines()
ok1 = open(R + "ownerkiln/rows_onez/rxfile_fire04_autotune_nom_cton_1z_mid.txt").read().splitlines()
st = open(R + "g1slow_plants/R_0_22000.txt").read().splitlines()
def pick(lines, key): return [l for l in lines if l.startswith("RXPROF %s " % key)][0]
head3 = [l for l in ok3 if l.startswith(("RXPLANT", "RXZ"))]
head1 = [l for l in ok1 if l.startswith(("RXPLANT", "RXZ"))]
headst = [l for l in st if l.startswith(("RXPLANT", "RXZ"))]
c04 = pick(ok1, 14).replace("RXPROF 14", "RXPROF 1"); c6 = pick(ok3, 15).replace("RXPROF 15", "RXPROF 2")
plain04 = "RXPROF 3 cone 19 xc 19 lpc 1.82530647 planf 0.999968349 n 2 | 150 956.798828 0 60 1056.79883 600 | plain cone 04 no candle"
stc04 = pick(st, 0).replace("RXPROF 0", "RXPROF 1"); stc6 = pick(st, 1).replace("RXPROF 1", "RXPROF 2")
stplain = "RXPROF 3 cone 19 xc 19 lpc 1.82530647 planf 0.357518759 n 1 | 150 1062.80005 0 | plain cone 04 no candle"
plants = [("ownerkiln3z", head3, E3, [c04, c6, plain04], 8.5), ("ownerkiln1z", head1, E1, [c04, c6, plain04], 8.5), ("stock", headst, {}, [stc04, stc6, stplain], 19.0)]
V = {"base": {}, "r1a": {"KILN_LHE_R1_C": "10", "KILN_LHE_R1_RATE": "30"}, "r2": {"KILN_LHE_R2_KEEP": "0", "KILN_LHE_R2_MAXC": "250"}}
names = {"1": "cone04+candle90", "2": "cone6", "3": "plain cone04"}
tmp = tempfile.mkdtemp(prefix="lhe_cn_", dir=os.environ.get("LHE_SCRATCH"))
def run(j):
    pl, head, env0, profs, amb, pid, var, rep = j
    pf = os.path.join(tmp, "p_%s_%s_%s_%d.txt" % (pl, pid, var, rep))
    open(pf, "w", newline="\n").write("\n".join(head + profs) + "\n")
    env = dict(os.environ, RX_FILE=pf, RX_PROF=pid, RX_QUIET="1", RX_MAX_H="60", RX_SEED=str(rep + 1), RX_START_C="%.1f" % (amb + 1.7 * rep), **env0, **V[var])
    o = subprocess.run([exe], capture_output=True, text=True, env=env, cwd=tmp).stdout
    m = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([+-][\d.]+) ([+-][\d.]+) ([+-][\d.]+) peakS (\d+) (\d+) (\d+) trips (\d+)", o)
    return (pl, pid, var, rep, m.groups() if m else None)
jobs = [(pl, h, e, p, a, pid, v, r) for (pl, h, e, p, a) in plants for pid in "123" for v in V for r in range(3)]
with ThreadPoolExecutor(6) as ex: res = list(ex.map(run, jobs))
os.makedirs(out, exist_ok=True)
lines = ["plant,profile,variant,rep,hours,cone_bot,cone_mid,cone_top,peak_bot,peak_mid,peak_top,trips"]
agg = {}
for pl, pid, var, rep, g in res:
    if g is None: lines.append("%s,%s,%s,%d,NA" % (pl, names[pid], var, rep)); continue
    lines.append("%s,%s,%s,%d,%s" % (pl, names[pid], var, rep, ",".join(g))); agg.setdefault((pl, pid, var), []).append([float(x) for x in g])
open(os.path.join(out, "cones.csv"), "w", newline="\n").write("\n".join(lines) + "\n")
for k, v in agg.items():
    n = len(v); mean = [sum(c) / n for c in zip(*v)]; hh = mean[0]
    print("%-12s %-16s %-4s n=%d end %dh%02dmin cone %+.2f %+.2f %+.2f peak %.0f %.0f %.0f trips %d" % (k[0], names[k[1]], k[2], n, int(hh), round((hh - int(hh)) * 60), mean[1], mean[2], mean[3], mean[4], mean[5], mean[6], max(c[7] for c in v)))
