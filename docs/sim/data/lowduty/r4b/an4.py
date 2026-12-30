import csv,sys,os,numpy as np
PFX=os.environ.get("PFX","tr")
def load(f):
    r=list(csv.reader(open(f))); h=r[0]; a=np.array([[float(x) for x in l] for l in r[1:]]); return {k:a[:,i] for i,k in enumerate(h)}
tag=sys.argv[1]
for m in ("carry",):
    d=load(f"{PFX}_{tag}_{m}_1.csv"); t=d["t"]; nz=sum(1 for k in d if k.startswith("sp"))
    h0=np.where(d["sp0"]>=89.99)[0][0]; t0=t[h0]
    for lab,(a,b) in (("30 min before entry",(t0-1800,t0)),("first 30 min of hold",(t0,t0+1800)),("hold 30-60 min",(t0+1800,t0+3600))):
        w=(t>=a)&(t<b)
        print(lab)
        wins=[]
        for z in range(nz):
            ws=w&(d[f"winstart{z}"]==1)
            on=d[f"onms{z}"][ws]; base=d[f"baseon{z}"][ws]
            pure=((base<10000)&(on>0)).sum(); added=((on>base+500)&(base>=10000)).sum()
            tot=ws.sum(); wins.append(set(t[ws][(d[f"onms{z}"][ws]>0)&(base<10000)]))
            print("  z%d windows %d, pure carry pulses %d, carry added onto base window %d, base>=10s windows %d, mean carry energy ms/window %.0f"%(z,tot,pure,added,(base>=10000).sum(),(on-base).clip(min=0).mean()))
