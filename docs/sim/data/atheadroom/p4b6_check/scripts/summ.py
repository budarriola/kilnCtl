import json,sys,collections
def kind(r):
    if r.get("inj") is None: return "NOINJ"
    t=r.get("trip",""); s=r.get("state","?")
    if s!="DONE" and t: who="guard1 trip zone "+t.split(" zone ",1)[-1][:1]
    elif s!="DONE": who="abort"
    else: who="test_stop" if r.get("dwell",0)==0 else "DONE dwell"
    return who
def load(f): 
    d=collections.defaultdict(dict)
    for l in open(f):
        r=json.loads(l); d[(r["br"],r["ct"],r["z"],r["rem"],r["dl"])][r["eng"]]=r
    return d
def table(f,out,names):
    d=load(f); rows=["bracket\tsensors\tzone(0 bottom,1 middle,2 top)\tpower_left\tdelay_s\tbefore_end_s_after_injection\tbefore_end\tafter_end_s_after_injection\tafter_end\tdelta_s\tpeak_true_element_over_level_C_after\tsaveable_before\tsaveable_after"]
    stats=collections.Counter(); mx=0; mxd=0
    for k in sorted(d):
        b,n=d[k]["base"],d[k]["new"]
        bd=b["end"]-b["inj"]; nd=n["end"]-n["inj"]; over=n["peak"]-n["level"]
        rows.append("\t".join(map(str,[k[0],k[1],k[2],k[3],k[4],bd,kind(b),nd,kind(n),nd-bd,f"{over:.1f}",b["stor"],n["stor"]])))
        if k[3]==0:
            mx=max(mx,over); mxd=max(mxd,nd-bd)
            if n["stor"]!="no": stats["dead saveable after"]+=1
        if n["stor"]!="no" and b["stor"]=="no": stats["became saveable"]+=1
        if n["stor"]=="no" and b["stor"]!="no": stats["became unsaveable"]+=1
    open(out,"w").write("\n".join(rows)+"\n")
    print(names,len(d),dict(stats),"dead: max peak over level %.1f, max later %d s"%(mx,mxd))
if __name__=="__main__":
    D="C:/wt/atp4b6_l764pj/docs/sim/data/atheadroom/p4b6_check/"
    table("res/d4.jsonl",D+"kill_dwell_sweep.tsv","dwell")
    table("C:/wt/atfall_scratch/res/ks1.jsonl",D+"kill_settle_sweep.tsv","settle")
