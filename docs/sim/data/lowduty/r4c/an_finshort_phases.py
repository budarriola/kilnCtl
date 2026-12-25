import csv,numpy as np
def load(f):
    r=list(csv.reader(open(f))); h=r[0]; a=np.array([[float(x) for x in l] for l in r[1:]]); return {k:a[:,i] for i,k in enumerate(h)}
D=load("fs_dev_rx.csv"); C=load("fs_carry_rx.csv"); R=load("fs_r2_rx.csv"); K=load("fs_r2k_rx.csv")
def seg(d,a,b):
    m=(d["t"]>=a)&(d["t"]<b); return m
for name,d in (("dev",D),("carry",C),("r2",R),("r2k",K)):
    print("==",name)
    for a,b in ((18000,22000),(22000,26000),(26000,30000),(30000,32000)):
        m=seg(d,a,b)
        lagmax=np.maximum.reduce([d["sp"][m]-d[f"m{z}"][m] for z in range(3)])
        lagmin=np.minimum.reduce([d["sp"][m]-d[f"m{z}"][m] for z in range(3)])
        print(f" {a}-{b}: lock frac {d['lock'][m].mean():.2f} gate? | sp rise {d['sp'][m][-1]-d['sp'][m][0]:.1f} | mean lag max-zone {lagmax.mean():.1f} min-zone {lagmin.mean():.1f} | mean duty "+" ".join("%.2f"%d[f'd{z}'][m].mean() for z in range(3))+" | backoff<-1 frac "+" ".join("%.2f"%(d[f'bo{z}'][m]<-1).mean() for z in range(3)))
# first time sp differs by >2C between dev and carry
n=min(len(D["t"]),len(C["t"]))
dd=np.abs(D["sp"][:n]-C["sp"][:n]); i=np.argmax(dd>2.0); print("first |sp dev-carry|>2:",D["t"][i], D["sp"][i],C["sp"][i])
# lock transitions
for name,d in (("dev",D),("carry",C)):
    l=d["lock"]; ch=np.where(np.diff(l)!=0)[0]
    print(name,"lock transitions (t,new):",[(int(d['t'][i+1]),int(l[i+1])) for i in ch if d['t'][i]>=18000][:40])
