import csv, sys, re, collections, itertools
def load(p):
    return list(csv.DictReader(open(p)))
def cycles(rows):
    """group rows by run key -> zone -> list of (cyc, A/h, start, period)"""
    d = collections.OrderedDict()
    for r in rows:
        if r["cyc"] == "": d.setdefault(r["key"], {}); continue
        d.setdefault(r["key"], {}).setdefault(int(r["zone"]), []).append((int(r["cyc"]), float(r["Ah"]), int(r["start"]), int(r["period"]), float(r["A"]), float(r["h"]), r))
    return d
def pct(v, q): 
    v = sorted(v); return v[min(len(v)-1, int(q*len(v)))]
def healthy_stats(path, arm=1):
    rows = load(path); d = cycles(rows)
    allv = []; worst = []
    for key, zs in d.items():
        for z, cs in zs.items():
            for c in cs:
                if c[0] > arm and c[1] >= 0: allv.append((c[1], key, z, c[0]))
    allv.sort()
    n = len(d); runs_with_cycles = sum(1 for k, zs in d.items() if zs)
    print(path.split("\\")[-1].split("/")[-1], "runs", n, "with cycles", runs_with_cycles, "judged cycle-zones", len(allv))
    if allv:
        print("  min A/h %.4f (%s z%d cyc%d); p1 %.3f p5 %.3f median %.3f" % (allv[0][0], allv[0][1], allv[0][2], allv[0][3], pct([a[0] for a in allv], .01), pct([a[0] for a in allv], .05), pct([a[0] for a in allv], .5)))
        for a in allv[:5]: print("   ", a)
    return d
def false_ends(d, t, N=3, arm=1):
    out = []
    for key, zs in d.items():
        for z, cs in zs.items():
            miss = 0
            for c in sorted(cs):
                if c[0] <= arm or c[1] < 0: continue
                if c[1] < t:
                    miss += 1
                    if miss >= N: out.append((key, z)); break
                else: miss = 0
    return out
if __name__ == "__main__":
    for p in sys.argv[1:]: healthy_stats(p)
