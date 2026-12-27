import csv,sys,statistics as st
R=list(csv.DictReader(open(sys.argv[1])))
for z in ("z0_temp_c","z1_temp_c","z2_temp_c","safety_tc_c"):
    out=[]
    for lo,hi in ((0,150),(150,400),(400,800),(800,1000)):
        v=[(float(r["elapsed_s"]),float(r[z])) for r in R if r.get(z) and r["elapsed_s"]]
        d=[]
        for a,b,c in zip(v,v[1:],v[2:]):
            if lo<=b[1]<hi and 5<b[0]-a[0]<20 and 5<c[0]-b[0]<20: d.append(b[1]-(a[1]+(c[1]-a[1])*(b[0]-a[0])/(c[0]-a[0])))
        if len(d)>20:
            s=sorted(map(abs,d)); out.append(f"{lo}-{hi}: n{len(d)} sd {st.pstdev(d)/1.225:.2f} p99 {s[int(.99*len(s))]:.2f} max {s[-1]:.2f}")
    print(z," | ".join(out))
