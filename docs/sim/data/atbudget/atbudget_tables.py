#!/usr/bin/env python
"""ATBUDGET tables. usage: atbudget_tables.py <csv>... ; prints per-row gains, flags, cones (worst |cone| per arm over the run's zones), trips."""
import csv, sys
ARMS = ["c04h0", "c04h10", "c6h0", "c6h10", "c10h0", "c10h10"]
def nums(s, nz):
    v = [float(x) for x in s.replace(" ", "").split("/") if x]
    return v[:nz]
def short(fl):
    for n in ("CP_NO_CURVE|", "CP_UNCONV|", "CLIMB_DONE|", "HR_FIRED|"): fl = fl.replace(n, "")
    return fl.replace("DWELL_DONE", "DD")
def rows(paths):
    for p in paths:
        for r in csv.DictReader(open(p)): r["_src"] = p; yield r
def line(r, nz):
    out = []
    for a in ARMS:
        c = nums(r.get(a + "_cone", ""), nz)
        out.append("%s" % ("/".join("%+.2f" % x for x in c) if c else "-"))
    kp = "/".join(r.get("z%d_Kp" % z, "nan") for z in range(nz)); ti = "/".join(r.get("z%d_Ti" % z, "nan") for z in range(nz))
    tr = sum(int(r.get(a + "_trips", "0") or 0) if (r.get(a + "_trips", "0") or "0").isdigit() else 0 for a in ARMS)
    return "%s | %s | %s | %s | %s->%s | %s | Kp %s Ti %s | %s | trips %s autotune %s" % (r["v"], r["ctot"], r["top"], r["end_h"], r["T_stated"], r["T_taken"], short(r["flag_names"]), kp, ti, " ; ".join(out), tr, r.get("autotune_trips", ""))
if __name__ == "__main__":
    nz = 1 if "--nz1" in sys.argv else 3
    for r in rows([a for a in sys.argv[1:] if not a.startswith("--")]):
        print(line(r, nz))
