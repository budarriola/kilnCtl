import csv,sys
for m in ("carry","r2","r2k"):
    w=list(csv.DictReader(open(f"fs_{m}_w.csv")))
    print("==",m)
    ev=[];tot=[0,0,0]
    for r in w:
        d=float(r["duty"]); base=int(d*60000); 
        if base<10000: base=0
        elif 60000-base<2000: base=60000   # near-1 rule, min_off unknown: approximate
        o=int(r["onms"])
        if o!=base and abs(o-base)>100: ev.append(r); tot[int(r["z"])]+=o-base
    print(" windows rendered != own rule:",len(ev)," net extra ms per zone",tot)
    for r in ev[:14]: print("  t",r["t"],"z",r["z"],"duty %.4f"%float(r["duty"]),"own %d"%int(float(r["duty"])*60000),"onms",r["onms"],"carry after",r["carry"],"bo",r["backoff"],"lock",r["lock"],"lag",r["lag"])
