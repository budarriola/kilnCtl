import runjobs, time, os, glob
while len(glob.glob(r"C:\wt\agewatch_s\out\H_*.done"))<60: time.sleep(10)
jobs=[]
P=list(runjobs.PLANTS)
for pl in P:
    zl=[2] if not pl.startswith("oz") else [-1]
    jobs.append((f"A30_8_{pl}",pl,{"AW_MIX":1,"AW_N":8,"AW_AGE_END":0.3,"AW_AGE_N":8,"AW_SERIES":101}))
    jobs.append((f"A15_3_{pl}",pl,{"AW_MIX":1,"AW_N":5,"AW_AGE_END":0.15,"AW_AGE_N":3,"AW_SERIES":102}))
    jobs.append((f"Z30_{pl}",pl,{"AW_MIX":1,"AW_N":6,"AW_AGE_END":0.3,"AW_AGE_N":4,"AW_AGE_ZONE":zl[0],"AW_SERIES":103}))
    jobs.append((f"NEW_{pl}",pl,{"AW_MIX":1,"AW_N":9,"AW_AGE_END":0.3,"AW_AGE_N":5,"AW_RENEW_AT":6,"AW_SERIES":104}))
    for ev in ["drop","lid","stop","bias"]:
        jobs.append((f"EV{ev}_{pl}",pl,{"AW_MIX":1,"AW_N":4,"AW_EV":ev,"AW_EV_K":1,"AW_SERIES":105}))
    jobs.append((f"TUBE_{pl}",pl,{"AW_MIX":1,"AW_N":4,"AW_TUBE":60,"AW_SERIES":106}))
runjobs.run(jobs)
