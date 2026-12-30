"""Compact Q1 table from split_<level>_<rate>.txt / split/base3z_*.csv: mid zone (z1) and bottom (z0), 3-zone ownerkiln nom, base."""
import csv
for z in (1, 0, 2):
    print(f"zone {z}: level rate | ramp phase mean P / I / FFhold / FFclimb (duty) | hold 0-30 min mean duty | reading over level at arrival, peak in first 30 min")
    for lv in (90, 120):
        for r in (60, 100, 150):
            rows = [x for x in csv.DictReader(open(f"split/base3z_{lv}_{r}.csv")) if int(x["z"]) == z]
            f = lambda x, k: float(x[k])
            ia = next(i for i, x in enumerate(rows) if f(x, "dwell") > 0.5)
            ta = f(rows[ia], "t")
            ramp = [x for x in rows if f(x, "t") < ta and f(x, "reading") > 25]
            hold = [x for x in rows if 0 <= f(x, "t") - ta < 1800]
            m = lambda g, k: sum(f(x, k) for x in g) / len(g)
            arr = f(rows[ia], "reading") - lv; pk = max(f(x, "reading") for x in hold) - lv
            hh = m(hold, "uhold_true")
            print(f"  {lv:3d} {r:4d} | P {m(ramp,'p'):+.3f} I {m(ramp,'i'):+.3f} FFh {m(ramp,'ffh'):.3f} FFc {m(ramp,'ffc'):.3f} (duty {m(ramp,'pdut'):.3f}, true hold need {m(ramp,'uhold_true'):.3f}) | hold duty {m(hold,'pdut'):.3f} (true need {hh:.3f}) | arrival {arr:+.1f}, peak {pk:+.1f}")
