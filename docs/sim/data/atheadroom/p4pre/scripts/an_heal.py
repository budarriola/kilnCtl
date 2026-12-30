import sys, re
# usage: an_heal.py base.f.txt t80.f.txt t85.f.txt   (the filtered files: no periodic HRC lines)
def load(p):
    L = open(p, errors="replace").read().splitlines()
    rows = []; head = ""; cur = None
    for i, l in enumerate(L):
        if l.startswith("-- ") or l.startswith("## ") or l.startswith("### "):
            head = l.strip()[:110]
        m = re.match(r"\s+T_test ([\d.nan]+) \(T\* ([\d.]+), true hold max ([\d.]+)\) dwell (\d+) s", l)
        if m:
            cur = dict(i=i, head=head, t=float(m.group(1)), tstar=float(m.group(2)), hold=float(m.group(3)), dwell=int(m.group(4)), name="", flags="", fire=None, preset="", tail="")
            rows.append(cur)
            for j in range(max(0, i - 3), i):
                if "HRC FIRE" in L[j]: cur["fire"] = L[j].strip()
            for j in range(i + 1, min(i + 4, len(L))):
                if "HRC FIRE" in L[j] and cur["fire"] is None and False: pass
                mm = re.match(r"\s+(\S+): ticks=(\d+) \(([\d.]+) h\) state=(\d+) flags=(0x[0-9A-Fa-f]+) .*?reason=\"([^\"]{0,60})", L[j])
                if mm: cur["name"] = mm.group(1); cur["flags"] = mm.group(5); cur["state"] = mm.group(4); cur["h"] = mm.group(3); cur["reason"] = mm.group(6)
                if "PRESET" in L[j]: cur["preset"] = L[j].strip()[:70]
    return rows
b, a, c = (load(p) for p in sys.argv[1:4])
print("rows", len(b), len(a), len(c))
n = 0
for k in range(min(len(b), len(a), len(c))):
    r0, r1, r2 = b[k], a[k], c[k]
    fl = lambda r: (r["flags"], r.get("state"))
    ch1 = (abs(r1["t"] - r0["t"]) > 0.5) or (r1["t"] != r1["t"]) != (r0["t"] != r0["t"]) or fl(r1) != fl(r0)
    ch2 = (abs(r2["t"] - r0["t"]) > 0.5) or fl(r2) != fl(r0)
    if ch1 or ch2:
        n += 1
        print("#%d [%s] %s %s\n    base: T_test %.1f (T* %.1f) true hold %.3f flags %s %s h | 0.80: T_test %.1f hold %.3f flags %s %s h | 0.85: T_test %.1f hold %.3f flags %s %s h" % (
            k, r0["head"][:90], r0["name"], r0["preset"], r0["t"], r0["tstar"], r0["hold"], r0["flags"], r0.get("h"), r1["t"], r1["hold"], r1["flags"], r1.get("h"), r2["t"], r2["hold"], r2["flags"], r2.get("h")))
print("changed rows:", n)
