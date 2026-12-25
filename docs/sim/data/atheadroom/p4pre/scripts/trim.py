import re, sys, os, glob
SRC = "C:/wt/atp4pre_scratch/out"
DST = "C:/wt/atp4pre_zhlzx3/docs/sim/data/atheadroom/p4pre"
os.makedirs(DST + "/rows", exist_ok=True); os.makedirs(DST + "/healthy", exist_ok=True); os.makedirs(DST + "/fire", exist_ok=True)
keep = re.compile(r"^(HRC|autotune:|  result zone|  detail zone|  phases:|  T_test|  u_cp|  first responses|  hold duty|RXPLANT|RXZ |RXGAINS|    HOLD true|  start estimate|  guard trips|    TRIP|    ORACLE)")
def trim(p, out):
    n = 0
    with open(out, "w", newline="\n") as f:
        for l in open(p, errors="replace"):
            l = l.rstrip("\r\n")
            m = re.match(r"^    (KP|TL) t=(\d+) ", l)
            if m:
                if int(m.group(2)) % 1800 == 0:
                    f.write(l + "\n"); n += 1
                continue
            if keep.match(l):
                f.write(l + "\n"); n += 1
    return n
for p in sorted(glob.glob(SRC + "/r_*.txt") + glob.glob(SRC + "/t1_*.txt") + glob.glob(SRC + "/lag_*.txt") + glob.glob(SRC + "/low_t8*_dwellprint.txt")):
    if "t1_nom.txt" in p or "t1b_" in p: continue
    out = DST + "/rows/" + os.path.basename(p)
    print(os.path.basename(p), trim(p, out))
for p in glob.glob(SRC + "/fire_fire_*.txt"):
    if p.endswith(".full.txt"): continue
    open(DST + "/fire/" + os.path.basename(p).replace("fire_fire_", "fire_"), "w").write(open(p).read())
    os.replace(DST + "/fire/" + os.path.basename(p).replace("fire_fire_", "fire_"), DST + "/fire/" + os.path.basename(p).replace("fire_fire_", "fire_"))
for p in glob.glob(SRC + "/rxfile_*.txt"):
    open(DST + "/fire/" + os.path.basename(p), "w").write(open(p).read())
