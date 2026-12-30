
import runjobs
jobs=[]
for i in range(10):
    for pl in runjobs.PLANTS:
        jobs.append((f"H_{pl}_{i}",pl,{"AW_MIX":1,"AW_N":4,"AW_SERIES":i}))
runjobs.run(jobs)
