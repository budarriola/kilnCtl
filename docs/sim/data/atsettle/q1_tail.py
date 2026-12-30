#!/usr/bin/env python3
"""Q1: the tail of the settle on the ownerkiln plant, from the ATSET trace lines (every 10 min of the settle) of the unmodified rule (mode 0).
usage: q1_tail.py <okdir> > q1_ownerkiln_tail.txt   Per bracket and level: settle length, the zone that ends it, error / 10 min slope / delivered duty of each zone at 1, 2 and 3 h."""
import re, sys
names = ["bottom", "middle", "top"]
print("bracket level   settle_h  last-zone  peak error over T_test (zone, C)   at 1 h: err C / slope C/h / duty per zone ; at 2 h ; at 3 h")
for br in ["nom", "low", "high", "asrun"]:
    for lvl in ["default", "cone6"]:
        try: t = open("%s/m0_%s_on/at_%s_cton_%s_relay.txt" % (sys.argv[1], br, br, lvl), errors="replace").read()
        except OSError: continue
        rows = re.findall(r"ATSET t (\d+) \|(.*)", t)
        ph = re.search(r"SETTLE@(\d+)s DWELL@(\d+)s", t)
        if not rows or not ph: print("%-5s %-7s no settle (run ended before)" % (br, lvl)); continue
        z = {int(n): re.findall(r"e (-?[\d.]+) sl (-?[\d.]+) d ([\d.]+)", r) for n, r in rows}
        pk = max(((float(x[0]), k) for n in z for k, x in enumerate(z[n])), default=(0, 0))
        last = max(range(3), key=lambda k: float(z[max(z)][k][0]))
        def at(h):
            n = min(z, key=lambda q: abs(q - h * 360))
            return " | ".join("%+.1f/%+.1f/%.2f" % tuple(map(float, x)) for x in z[n]) if abs(n - h * 360) <= 30 else "-"
        print("%-5s %-7s %5.2f      %-7s    %+.1f (%s)                      1h: %s ; 2h: %s ; 3h: %s" % (br, lvl, (int(ph.group(2)) - int(ph.group(1))) / 3600, names[last], pk[0], names[pk[1]], at(1), at(2), at(3)))
