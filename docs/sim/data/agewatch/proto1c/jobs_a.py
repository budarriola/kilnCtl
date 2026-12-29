"""job set A: the healthy series and the old scenarios again with the mains model on (same plants, seeds and profiles as phase 1 / 1b)."""
import run1c as R
P=list(R.PLANTS); jobs=[]
for i in range(22):
    for pl in P: jobs.append((f"H_{pl}_{i}",pl,{"AW_N":4,"AW_SERIES":i}))
for sd in (105,107,108):
    for ev in ["drop","lid","stop","bias"]:
        for pl in P: jobs.append((f"EV{ev}{'' if sd==105 else sd}_{pl}",pl,{"AW_N":4,"AW_EV":ev,"AW_EV_K":1+(sd%2),"AW_SERIES":sd}))
for pl in P:
    jobs.append((f"TUBE_{pl}",pl,{"AW_N":4,"AW_TUBE":60,"AW_SERIES":106}))
    jobs.append((f"NOCT_{pl}",pl,{"AW_N":4,"AW_SERIES":201,"AW_TUBE":60,"AW_CT_MASK":0}))
    jobs.append((f"A30_8_{pl}",pl,{"AW_N":8,"AW_AGE_END":0.3,"AW_AGE_N":8,"AW_SERIES":101}))
    jobs.append((f"A15_3_{pl}",pl,{"AW_N":5,"AW_AGE_END":0.15,"AW_AGE_N":3,"AW_SERIES":102}))
    jobs.append((f"Z30_{pl}",pl,{"AW_N":6,"AW_AGE_END":0.3,"AW_AGE_N":4,"AW_AGE_ZONE":R.zone_of(pl,2),"AW_SERIES":103}))
    jobs.append((f"NEW_{pl}",pl,{"AW_N":9,"AW_AGE_END":0.3,"AW_AGE_N":5,"AW_RENEW_AT":6,"AW_SERIES":104}))
for sd in (401,402,403):
    for pl in P:
        for (aend,an) in (((0.15,3),(0.10,3),(0.30,3)) if sd==401 else ((0.15,3),)):
            jobs.append((f"AR{int(aend*100)}_{sd}_{pl}",pl,{"AW_N":7,"AW_AGE_END":aend,"AW_AGE_N":an,"AW_AGE_START":2,"AW_SERIES":sd}))
R.run(jobs)
