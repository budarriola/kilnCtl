import os; os.environ["AWEXE"]=r"C:\wt\agewatch_s\snap3\aw.exe"
import runjobs, time, glob
while len(glob.glob(r"C:\wt\agewatch_s\out\ADJ_*.done"))<52: time.sleep(15)
jobs=[]
cases={"tcbias":{"AW_EV":"bias","AW_EV_K":3,"AW_EV_FROM":1,"AW_BIAS_ZONE":0},
       "leak10":{"AW_EV":"leak","AW_EV_K":3,"AW_EV_FROM":1,"AW_LEAK":0.10},
       "tcdrop":{"AW_EV":"drop","AW_EV_K":3,"AW_EV_FROM":1}}
for c,e in cases.items():
    for pl in ("small","ok2"):
        for arm in (0,1):
            env=dict(e); env.update({"AW_N":9,"AW_SERIES":500,"AW_ADJ":arm,"AW_ADJ_CLI":r"C:\wt\agewatch_s\aw_adj_cli.py","AW_ADJ_STATE":rf"C:\wt\agewatch_s\out\BRK_{c}_{pl}_{arm}.pkl"})
            jobs.append((f"BRK_{c}_{pl}_{arm}",pl,env))
runjobs.run(jobs)


