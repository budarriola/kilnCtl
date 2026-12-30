"""Q5: difference of cone offset and end time against the 10 s setting, with the replicate range of the 10 s setting as the noise reference.
Usage: python q5_deltas.py   (run in the data folder; reads rep_amb*/fire_matrix.csv)"""
import csv, statistics as st
reps = ["rep_amb0", "rep_amb0.5", "rep_amb-0.5"]
F = [list(csv.DictReader(open(f"{r}/fire_matrix.csv"))) for r in reps]
for cone in ("cone04", "cone04c", "cone6"):
    for p in ["small20", "size1h1z", "one_x1", "size90min3z", "own_bare", "own_tube", "ownerkiln"]:
        def get(m):
            v = [r for f in F for r in f if r['plant'] == p and r['cone'] == cone and r['minon_ms'] == m]
            return st.mean(float(x['cone_off_mean']) for x in v), st.mean(float(x['total_s']) for x in v) / 3600, [float(x['cone_off_mean']) for x in v], [float(x['total_s']) / 3600 for x in v]
        b = get('10000'); out = []
        for m in ('5000', '2000', '1000', '0'):
            g = get(m); out.append(f"{m}: dcone {g[0]-b[0]:+.3f} dh {g[1]-b[1]:+.3f}")
        print(cone, p, "replicate range at 10 s: cone %.3f h %.3f" % (max(b[2]) - min(b[2]), max(b[3]) - min(b[3])), " | ".join(out))
