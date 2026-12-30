import csv,sys,os,numpy as np
PFX=os.environ.get("PFX","tr")
def load(f):
    r=list(csv.reader(open(f))); h=r[0]; a=np.array([[float(x) for x in l] for l in r[1:]]); return {k:a[:,i] for i,k in enumerate(h)}
for tag in sys.argv[1:]:
  print("==",tag)
  for m in ("dev","carry","ideal"):
    d=load(f"{PFX}_{tag}_{m}_1.csv"); nz=sum(1 for k in d if k.startswith("sp"))
    t=d["t"]
    sp=[d[f"sp{z}"] for z in range(nz)]; me=[d[f"meas{z}"] for z in range(nz)]; tr=[d[f"true{z}"] for z in range(nz)]
    hold=np.where(sp[0]>=89.99)[0]; h0=hold[0] if len(hold) else 0
    t0=t[h0]
    out=[]
    for z in range(nz):
        mz=me[z]; tz=tr[z]
        pk=mz.max(); eo=(mz[:h0+1200]).max()-90 if True else 0
        above=(tz>100).sum()/60.0; abovem=(mz>100).sum()/60.0
        late=(t>=t0+1800)&(t<=t0+3600)
        rip=mz[late].max()-mz[late].min() if late.any() else float('nan')
        out.append((pk,mz[h0:h0+1200].max()-90,tz.max(),above,abovem,rip,d[f"i{z}"][h0],d[f"p{z}"][h0],d[f"ff{z}"][h0]))
    print(m,"hold entry t=%d"%t0)
    for z,o in enumerate(out): print("  z%d peak_meas %.1f entry_over %.1f true_peak %.1f min>100(true) %.1f min>100(meas) %.1f ripple30-60 %.1f | at entry I %.3f P %.3f FF %.3f"%((z,)+o))
    # pulses in the 30 minutes before hold entry
    w=(t>=t0-1800)&(t<t0)
    pulses=[]
    for z in range(nz):
        on=d[f"relay{z}"][w]; pulses.append(int(((on[1:]==1)&(on[:-1]==0)).sum()))
    print("  relay on-edges in 30min before entry per zone",pulses)
