"""LOWTEMP-FF Q1: command split (P, I, FF hold, FF climb, coupling) against the plant's true need, per zone, start to 30 min into the hold.
Usage: python run_split.py <rx exe> <plant file> <outdir> <name> --level 90 --rate 150 [--rep 0] [--env K=V ...]
Writes <outdir>/<name>_<level>_<rate>.csv (RX_TRACE3 rows, 60 s windows) and prints a table per zone for 5 phases:
ramp 20-60 C, ramp 60 C to level-15, last 15 C of ramp, hold 0-10 min, hold 10-30 min. Needs a build with lowtemp_ff_trace.patch.txt."""
import subprocess, sys, os, csv, argparse, tempfile
ap = argparse.ArgumentParser()
ap.add_argument("exe"); ap.add_argument("plant"); ap.add_argument("out"); ap.add_argument("name")
ap.add_argument("--level", type=float, default=90); ap.add_argument("--rate", type=float, default=150); ap.add_argument("--rep", type=int, default=0)
ap.add_argument("--amb", type=float, default=8.5); ap.add_argument("--env", action="append", default=[]); ap.add_argument("--hold", default="3600"); ap.add_argument("--minon", default="10000")
a = ap.parse_args()
src = [l for l in open(a.plant) if l.startswith(("RXPLANT", "RXZ"))]
nz = sum(1 for l in src if l.startswith("RXZ"))
tmp = tempfile.mkdtemp(prefix="lt_split_", dir=os.environ.get("LT_SCRATCH"))
pf = os.path.join(tmp, "plant.txt"); tr = os.path.join(tmp, "tr3.csv")
with open(pf, "w", newline="\n") as f:
    f.writelines(src); f.write(f"RXPROF 1 cone 29 xc 29 lpc 0.604096545 planf 1.0 n 1 | {a.rate:g} {a.level:g} {a.hold} | hold {a.level:g}\n")
env = dict(os.environ, RX_FILE=pf, RX_PROF="1", RX_TRACE3=tr, RX_QUIET="1", RX_MAX_H="6", KILN_LHM_MINON_MS=a.minon, RX_SEED=str(a.rep + 1), RX_START_C=f"{a.amb + 1.7 * a.rep:.1f}", **dict(e.split("=", 1) for e in a.env))
subprocess.run([a.exe], capture_output=True, text=True, env=env, cwd=tmp)
rows = list(csv.DictReader(open(tr)))
os.makedirs(a.out, exist_ok=True)
import shutil; shutil.copy(tr, os.path.join(a.out, f"{a.name}_{a.level:g}_{a.rate:g}.csv"))
f = lambda r, k: float(r[k])
for z in range(nz):
    zr = [r for r in rows if int(r["z"]) == z]
    ia = next((i for i, r in enumerate(zr) if f(r, "dwell") > 0.5), None)
    if ia is None: print("zone", z, "never reached the hold"); continue
    ta = f(zr[ia], "t")
    ph = {"ramp<60C": lambda r: f(r, "t") < ta and f(r, "reading") < 60 and f(r,"reading") > 25,
          f"ramp60-{a.level-15:g}": lambda r: f(r, "t") < ta and 60 <= f(r, "reading") < a.level - 15,
          "last15C": lambda r: f(r, "t") < ta and f(r, "reading") >= a.level - 15,
          "hold0-10m": lambda r: 0 <= f(r, "t") - ta < 600, "hold10-30m": lambda r: 600 <= f(r, "t") - ta < 1800}
    print(f"zone {z}: arrival t={ta:.0f} s; means of 60 s windows: P I FFhold FFclimb coup | cmd on | true_hold true_climb(rate*tau/K) | peak reading-lvl")
    for nm, fn in ph.items():
        g = [r for r in zr if fn(r)]
        if not g: continue
        m = lambda k: sum(f(r, k) for r in g) / len(g)
        tc = sum(max(f(r, "rate"), 0) / 3600.0 * f(r, "tau_true") / f(r, "k_true") for r in g if f(r, "k_true") > 0) / len(g)
        pk = max(f(r, "reading") for r in g) - a.level
        print(f"  {nm:12s} n={len(g):3d} P {m('p'):+.3f} I {m('i'):+.3f} FFh {m('ffh'):.3f} FFc {m('ffc'):.3f} coup {m('coup'):+.3f} | duty {m('pdut'):.3f} on {m('on'):.3f} | true_hold {m('uhold_true'):.3f} true_climb {tc:.3f} | read-lvl max {pk:+.1f}")
