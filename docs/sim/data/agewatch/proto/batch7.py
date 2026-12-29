import os; os.environ["AWEXE"]=r"C:\wt\agewatch_s\snap3\aw.exe"
import runjobs, time, glob
while len(glob.glob(r"C:\wt\agewatch_s\out\BRK_*.done"))<12: time.sleep(15)
jobs=[]
for sd in (601,):
    for pl in runjobs.PLANTS:
        jobs.append((f"NOISE8_{sd}_{pl}",pl,{"AW_MIX":1,"AW_N":4,"AW_SERIES":sd,"RX_NOISE_C":8}))
runjobs.run(jobs)

