import csv,sys
def load(f): return {(r["grp"],r["v"],r["inj"],r["noise"],r["seed"]):r for r in csv.DictReader(open(f))}
D=load('weld_dev.csv'); N=load(sys.argv[1]); H=load(sys.argv[2])
res={}
for k in D:
    d=D[k]; n=N[k]
    dd=d["trip_guard"]=="guard 3" and d["inj_s"]; nn=n["trip_guard"]=="guard 3" and n["inj_s"]
    if dd and not nn: print("LOST",k)
    if nn and not dd: print("NEW",k)
    if dd and nn: res.setdefault(k[3],[]).append((float(n["delay_s"])-float(d["delay_s"]),float(n["trip_C"])-float(d["trip_C"])))
for nz,l in res.items(): print(nz,len(l),"max extra s",max(x[0] for x in l),"max extra C",max(x[1] for x in l))
print("rows different from HEAD trip_s",sum(1 for k in H if H[k]["trip_s"]!=N[k]["trip_s"]),"of",len(H))
