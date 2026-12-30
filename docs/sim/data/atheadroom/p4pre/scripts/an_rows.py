import sys, re, os, glob
sys.path.insert(0, "C:/wt/atp4pre_zhlzx3/docs/sim/data/ownerkiln")
import ownerkiln_rows as R

def hm(s):
    m = int(round(s / 60.0)); return "%d h %02d min" % (m // 60, m % 60)

def summarize(path):
    t = open(path, errors="replace").read()
    fire = re.search(r"HRC FIRE n=(\d+) zone (\d) level ([\d.]+) P ([\d.]+) thr ([\d.]+)", t)
    # last HRC line before fire (U)
    out = {}
    out["file"] = os.path.basename(path)
    if fire:
        n = int(fire.group(1))
        out["fire"] = "%s (n=%d) zone %s level %s P %s" % (hm(n * 10.0), n, fire.group(2), fire.group(3), fire.group(4))
    else:
        out["fire"] = "none"
    ts = re.search(r"T_test ([\d.]+) \(T\* ([\d.]+), true hold max ([\d.]+)\) dwell (\d+) s K_i err ([\d.nan]+) w_i err ([\d.nan]+)", t)
    out["ttest"] = ts.groups() if ts else None
    out["row"] = R.autotune_row(t)
    ph = re.search(r"^  phases:(.*?);", t, re.M)
    out["phases"] = ph.group(1).strip() if ph else ""
    return out

if __name__ == "__main__":
    for p in sorted(glob.glob(sys.argv[1])):
        o = summarize(p)
        print("==", o["file"]); print(" fire:", o["fire"]); print(" T_test/T*/true hold max/dwell/Kerr/werr:", o["ttest"]); print(" phases:", o["phases"]); print(" row:", o["row"])
