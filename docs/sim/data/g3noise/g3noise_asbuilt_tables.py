# as-built tables (docs/sim/G3NOISE_STUDY.md section 10): usage python g3noise_asbuilt_tables.py (cwd with sweep_new.csv, weld_dev.csv, weld_new.csv; the sweep csv is not committed, regenerate with g3noise_sweep.py --modes 2 on the real build)
import csv, collections
S=list(csv.DictReader(open('sweep_new.csv')))
GN={"fail":"(a) four failing plants (v2, no CT)","onez":"(b) healthy one-zone plants (6 plants x 3 profiles)","three":"(c) standard 3-zone (reh3 v0, v2 x1.5; 3 profiles)","owner":"(d) ownerkiln nom 3-zone (h10 cone 6)"}
NOISE=["%.1f"%(0.5*i) for i in range(9)]
print("| group | cells | "+" | ".join(NOISE)+" |\n|---|---|"+"---|"*9)
for g in GN:
    rs=[r for r in S if r["grp"]==g]
    if not rs: continue
    cells=len({(r["v"],r["c"],r["pwr"],r["prof"]) for r in rs})
    out=[]
    for n in NOISE:
        x=[r for r in rs if "%.1f"%float(r["noise"])==n]
        out.append("%d/%d"%(sum(r['trip_guard']=='guard 3' for r in x),len(x)))
    print("| %s | %d | "%(GN[g],cells)+" | ".join(out)+" |")
print()
c=collections.Counter((r["noise"],r["trip_guard"]) for r in S if r["flt"]=="1")
print("other guards:",dict(sorted(c.items())))
# weld
def load(f): 
    d={}
    for r in csv.DictReader(open(f)): d[(r["grp"],r["v"],r["inj"],r["noise"],r["seed"])]=r
    return d
D=load('weld_dev.csv'); N=load('weld_new.csv')
PL={("onez","0"):"one-zone v0 x1.5",("onez","2"):"one-zone v2 x1.5",("three","0"):"3-zone v0 x1.5",("three","2"):"3-zone v2 x1.5",("owner","3"):"ownerkiln nom 3-zone"}
keys=sorted({k[:4] for k in D},key=lambda x:(x[0],x[1],{"300":0,"600":1,"1000":2,"hold":3}[x[2]],float(x[3])))
print("| plant | injection | noise | dev detected / n | dev delay s | dev T at trip C | new detected | extra s (max) | extra C (max) | lost |")
print("|---|---|---|---|---|---|---|---|---|---|")
worst={}
for k in keys:
    seeds=[kk[4] for kk in D if kk[:4]==k]
    dd={s:D[k+(s,)] for s in seeds if D[k+(s,)]["trip_guard"]=="guard 3" and D[k+(s,)]["inj_s"]}
    nn={s:N[k+(s,)] for s in seeds if k+(s,) in N and N[k+(s,)]["trip_guard"]=="guard 3" and N[k+(s,)]["inj_s"]}
    newonly=[s for s in nn if s not in dd]
    if not dd and not nn: continue
    lost=[s for s in dd if s not in nn]
    ex_d=[float(nn[s]["delay_s"])-float(dd[s]["delay_s"]) for s in dd if s in nn]
    ex_c=[float(nn[s]["trip_C"])-float(dd[s]["trip_C"]) for s in dd if s in nn]
    dl=[float(r["delay_s"]) for r in dd.values()]; tt=[float(r["trip_C"]) for r in dd.values()]
    print("| %s | %s | %s | %d/%d | %s | %s | %d (+%d new) | %s | %s | %d |"%(PL[(k[0],k[1])],k[2],k[3],len(dd),len(seeds),"%.0f..%.0f"%(min(dl),max(dl)) if dl else "-","%.0f..%.0f"%(min(tt),max(tt)) if tt else "-",len(nn),len(newonly),"%+.0f"%max(ex_d) if ex_d else "-","%+.0f"%max(ex_c) if ex_c else "-",len(lost)))
    w=worst.setdefault(k[3],[0,0,0,0]); 
    if ex_d: w[0]=max(w[0],max(ex_d)); w[1]=max(w[1],max(ex_c))
    w[2]+=len(lost); w[3]+=len(newonly)
print(worst)
