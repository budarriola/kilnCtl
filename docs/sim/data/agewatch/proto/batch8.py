import runjobs, time, glob
P=list(runjobs.PLANTS)
# adjustment study: same seeds, arm 0 (off) and 1 (on)
cases={"heal":{"AW_N":8},
 "age8":{"AW_N":8,"AW_AGE_END":0.3,"AW_AGE_N":8},
 "age24":{"AW_N":24,"AW_AGE_END":0.3,"AW_AGE_N":24},
 "zone":{"AW_N":8,"AW_AGE_END":0.3,"AW_AGE_N":4,"AW_AGE_ZONE":2},
 "newel":{"AW_N":10,"AW_AGE_END":0.3,"AW_AGE_N":5,"AW_RENEW_AT":6},
 "kp30":{"AW_N":8,"AW_KMULT":1.3},"km30":{"AW_N":8,"AW_KMULT":0.7},
 "ladder":{"AW_N":8,"AW_LADDER_LOAD":1}}
jobs=[]
for c,e in cases.items():
    for pl in P:
        if c=="age24" and pl not in ("small","ok2","oz44"): continue
        if c=="zone" and pl.startswith("oz"): continue
        for arm in (0,1):
            env=dict(e); env.update({"AW_SERIES":300,"AW_ADJ":arm,"AW_ADJ_CLI":r"C:\wt\agewatch_s\aw_adj_cli.py","AW_ADJ_STATE":rf"C:\wt\agewatch_s\out\ADJ_{c}_{pl}_{arm}.pkl"})
            jobs.append((f"ADJ_{c}_{pl}_{arm}",pl,env))
runjobs.run(jobs)





