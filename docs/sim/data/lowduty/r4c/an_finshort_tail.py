import csv,numpy as np
def load(f):
    r=list(csv.reader(open(f))); h=r[0]; a=np.array([[float(x) for x in l] for l in r[1:]]); return {k:a[:,i] for i,k in enumerate(h)}
for nm in ("dev","carry"):
    d=load(f"fs_{nm}_rx.csv"); print("==",nm,"  t sp lock | m0 m1 m2 | d0 d1 d2 | bo0 bo1 bo2 | lag0 lag1 lag2")
    for tt in range(29400,32100,180):
        i=np.searchsorted(d["t"],tt)
        # average duty/bo over the previous 180 s
        j=max(i-18,0)
        print(tt,"%.1f"%d["sp"][i],int(d["lock"][i]),"|"," ".join("%.1f"%d[f"m{z}"][i] for z in range(3)),"|"," ".join("%.2f"%d[f"d{z}"][j:i+1].mean() for z in range(3)),"|"," ".join("%.1f"%d[f"bo{z}"][i] for z in range(3)),"|"," ".join("%.1f"%(d["sp"][i]-d[f"m{z}"][i]) for z in range(3)))
