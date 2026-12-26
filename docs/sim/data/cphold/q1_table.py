"""Q1 table: per zone the first minute from which the production fit's u_inf stays within 0.02 / 0.05 of the final fit (all samples), and the first minute each condition of the production rule holds for the zone.
usage: q1_table.py replay.txt  (output of cp_replay)"""
import sys, csv
L = open(sys.argv[1]).read().splitlines()
fin = [float(x) for x in L[0].split("u_inf")[1].split("tau_s")[0].split()]
R = [l.split(",") for l in L[2:] if l and l[0].isdigit()]
for z in range(3):
    rows = [(int(r[0]), float(r[2]), int(r[7]), int(r[8])) for r in R if int(r[1]) == z]
    def first_within(tol):
        for i, (m, u, c1, c2) in enumerate(rows):
            if all(abs(x[1] - fin[z]) <= tol for x in rows[i:]): return m
        return None
    def first_cond(idx):
        for i, r in enumerate(rows):
            if all(x[idx] for x in rows[i:]): return r[0]
        return None
    print("zone %d final u_inf %.4f: within 0.02 from min %s, within 0.05 from min %s; 2%% lag test passes from min %s, tau rule passes from min %s" % (z, fin[z], first_within(0.02), first_within(0.05), first_cond(2), first_cond(3)))
