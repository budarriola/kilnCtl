"""Builds the markdown tables of docs/sim/LOWHOLD_MINON_STUDY.md from the matrices. Usage: python make_tables.py <dir_with_amb0,amb0.5,amb-0.5>"""
import csv, sys, os, statistics as st
d = sys.argv[1]
reps = ["rep_amb0", "rep_amb0.5", "rep_amb-0.5"]
def load(rep, kind):
    return list(csv.DictReader(open(os.path.join(d, rep, kind + "_matrix.csv"))))
MIN = ["10000", "5000", "2000", "1000", "0"]
LBL = {"10000": "10 s", "5000": "5 s", "2000": "2 s", "1000": "1 s", "0": "none"}
PL = ["small20", "size1h1z", "one_x1", "one_x2", "size90min3z", "own_bare", "own_tube", "ownerkiln"]
def hold_tables():
    H = [load(r, "hold") for r in reps]
    for lvl in (90, 120, 200):
        for rate in (60, 150):
            print(f"\n### Hold {lvl} C after a ramp of {rate} C/h (reading: mean / peak / trough, entry overshoot of the reading, element node peak, relay on-edges per hour per zone; three replicates averaged)\n")
            print("| plant (gains) | " + " | ".join(LBL[m] for m in MIN) + " |")
            print("|---|" + "---|" * len(MIN))
            for p in PL:
                cells = []
                g = ""
                for m in MIN:
                    vals = []
                    for h in H:
                        for r in h:
                            if r["plant"] == p and int(r["level_c"]) == lvl and int(r["rate_c_h"]) == rate and r["minon_ms"] == m:
                                vals.append(r); g = r["gains"]
                    f = lambda k: st.mean(float(v[k]) for v in vals)
                    cells.append(f"{f('mean_read'):.1f} / {f('peak_read'):.1f} / {f('trough_read'):.1f}; ent {f('entry_ovs_read'):.1f}; el {f('peak_true'):.0f}; {f('ops_per_h_zone'):.0f}/h")
                print(f"| {p} ({g}) | " + " | ".join(cells) + " |")
def fire_tables():
    F = [load(r, "fire") for r in reps]
    for cone in ("cone04", "cone04c", "cone6"):
        print(f"\n### Firing {cone}: end time (h), cone offset mean over zones, relay on-edges per zone per firing (mean of three replicates; range of the cone offset in brackets)\n")
        print("| plant | " + " | ".join(LBL[m] for m in MIN) + " |")
        print("|---|" + "---|" * len(MIN))
        for p in ["small20", "size1h1z", "one_x1", "size90min3z", "own_bare", "own_tube", "ownerkiln"]:
            cells = []
            for m in MIN:
                vs = [r for f in F for r in f if r["plant"] == p and r["cone"] == cone and r["minon_ms"] == m]
                t = st.mean(float(v["total_s"]) for v in vs) / 3600
                c = [float(v["cone_off_mean"]) for v in vs]
                o = st.mean(float(v["ops_per_zone_mean"]) for v in vs)
                cells.append(f"{t:.2f} h, {st.mean(c):+.2f} ({min(c):+.2f}..{max(c):+.2f}), {o:.0f}")
            print(f"| {p} | " + " | ".join(cells) + " |")
def wear_table():
    F = [load(r, "fire") for r in reps]
    print("\n### Relay on-edges per firing per zone (bottom/middle/top; mean of three replicates, rounded) and firings to 100,000 for the busiest zone\n")
    print("| plant, profile | " + " | ".join(LBL[m] for m in MIN) + " |")
    print("|---|" + "---|" * len(MIN))
    for p in ["small20", "size90min3z", "own_tube", "ownerkiln"]:
        for cone in ("cone04", "cone04c", "cone6"):
            cells = []
            for m in MIN:
                vs = [r for f in F for r in f if r["plant"] == p and r["cone"] == cone and r["minon_ms"] == m]
                z = [st.mean(float(v["ops_z%d" % i]) for v in vs) for i in range(3)]
                nz = int(vs[0]["nz"])
                zz = z[:nz]
                cells.append("/".join(f"{x:.0f}" for x in zz) + f" ({100000 / max(zz):.0f})")
            print(f"| {p}, {cone} | " + " | ".join(cells) + " |")
if __name__ == "__main__":
    hold_tables(); fire_tables(); wear_table()
