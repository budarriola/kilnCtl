import csv,sys,numpy as np
def load(f):
    r=list(csv.reader(open(f))); h=r[0]; a=np.array([[float(x) for x in l] for l in r[1:]]); return {k:a[:,i] for i,k in enumerate(h)}
for tag in ("ob3","ot3","s20","ob1"):
  for m in ("dev","carry","r2","r2k","ideal"):
    d=load(f"t/{tag}_{m}_1.csv"); nz=sum(1 for k in d if k.startswith("sp")); t=d["t"]
    sp0=d["sp0"]; h0=np.where(sp0>=89.99)[0][0]; t0=t[h0]
    dt=t[1]-t[0]
    pk=max(d[f"meas{z}"].max() for z in range(nz))
    eo=max(d[f"meas{z}"][h0:h0+int(1200/dt)].max() for z in range(nz))-90
    ab=max((d[f"meas{z}"]>100).sum() for z in range(nz))*dt/60
    abt=max((d[f"true{z}"]>100).sum() for z in range(nz))*dt/60
    late=(t>=t0+1800)&(t<=t0+3600)
    rip=max(d[f"meas{z}"][late].max()-d[f"meas{z}"][late].min() for z in range(nz))
    print(f"{tag} {m:6s} peak {pk:.1f} eo {eo:+.2f} min>100 {ab:.1f} ({abt:.1f}) ripple {rip:.1f}")
