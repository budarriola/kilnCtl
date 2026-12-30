import csv,sys,numpy as np
def load(f):
    r=list(csv.reader(open(f))); h=r[0]; a=np.array([[float(x) for x in l] for l in r[1:]]); return {k:a[:,i] for i,k in enumerate(h)}
tag,m=sys.argv[1],sys.argv[2]; d=load(f"tr_{tag}_{m}_1.csv"); t=d["t"]; a=int(sys.argv[3]); b=int(sys.argv[4])
nz=sum(1 for k in d if k.startswith("sp"))
print("t  | per zone: meas relay duty onms carry I")
for i in range(len(t)):
    if a<=t[i]<=b: print(int(t[i]),"|"," | ".join("%.1f %d %.3f %d %d %.3f"%(d[f"meas{z}"][i],d[f"relay{z}"][i],d[f"duty{z}"][i],d[f"onms{z}"][i],d[f"carry{z}"][i],d[f"i{z}"][i]) for z in range(nz)))
