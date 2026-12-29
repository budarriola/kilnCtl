import os; os.environ["AWEXE"]=r"C:\wt\agewatch_s\snap4\aw.exe"
import runjobs, time, glob
while len(glob.glob(r"C:\wt\agewatch_s\out\NOISE8_*.done"))<6: time.sleep(15)
cases={"age8":{"AW_N":8,"AW_AGE_END":0.3,"AW_AGE_N":8},
 "zone":{"AW_N":8,"AW_AGE_END":0.3,"AW_AGE_N":4,"AW_AGE_ZONE":2},
 "newel":{"AW_N":10,"AW_AGE_END":0.3,"AW_AGE_N":5,"AW_RENEW_AT":6}}
sel={"age8":list(runjobs.PLANTS),"zone":["ok2","ok5","large","small"],"newel":["small","ok2","oz44"]}
jobs=[]
for c,e in cases.items():
    for pl in sel[c]:
        env=dict(e); env.update({"AW_SERIES":300,"AW_ADJ":2})
        jobs.append((f"ADJ_{c}_{pl}_2",pl,env))
runjobs.run(jobs)

