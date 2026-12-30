import csv,sys,numpy as np
def load(f):
    r=list(csv.reader(open(f))); h=r[0]; a=np.array([[float(x) for x in l] for l in r[1:]]); return {k:a[:,i] for i,k in enumerate(h)}
tag=sys.argv[1]; z=int(sys.argv[2]); a=int(sys.argv[3]); b=int(sys.argv[4]); st=int(sys.argv[5])
for m in ("dev","carry","ideal"):
    d=load(f"tr_{tag}_{m}_1.csv"); t=d["t"]
    print("==",m,"zone",z)
    print("  t  sp  meas  true duty relay onms carry P I FF")
    for i in range(len(t)):
        if a<=t[i]<=b and (t[i]-a)%st==0:
            print("  %5d %6.1f %6.1f %6.1f %.3f %d %6d %5d %.3f %.3f %.3f"%(t[i],d[f"sp{z}"][i],d[f"meas{z}"][i],d[f"true{z}"][i],d[f"duty{z}"][i],d[f"relay{z}"][i],d[f"onms{z}"][i],d[f"carry{z}"][i],d[f"p{z}"][i],d[f"i{z}"][i],d[f"ff{z}"][i]))
