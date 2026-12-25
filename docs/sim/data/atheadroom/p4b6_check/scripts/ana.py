import json,sys,collections
rows=[json.loads(l) for l in open(sys.argv[1])]
d=collections.defaultdict(dict)
for r in rows: d[(r["br"],r["ct"],r["z"],r["rem"],r["dl"])][r["eng"]]=r
def kind(r):
    if r.get("inj") is None: return "NOINJ:"+r.get("state","?")
    t=r.get("trip",""); s=r.get("state","?")
    if s!="DONE" and t: who="trip "+t.split(" zone ",1)[-1][:2]+"/G1"
    elif s!="DONE": who="abort"
    else: who="DONE:"+("stop" if r.get("dwell",0)==0 else "dwell")
    if r.get("stor","no")!="no": who+=" SAVE("+r["stor"]+")"
    return who
for k in sorted(d):
    b,n=d[k].get("base"),d[k].get("new")
    if not b or not n: continue
    if b.get("inj") is None or n.get("inj") is None: print(k,"no injection",kind(b),kind(n)); continue
    bd=b["end"]-b["inj"]; nd=n["end"]-n["inj"]; over=n["peak"]-n["level"]
    flag=""
    if k[3]==0 and n.get("stor","no")!="no": flag+=" SAVEABLE-DEAD"
    if k[3]==0 and nd-bd>1200: flag+=" EXTRA>20min"
    if over>15: flag+=" OVER+15"
    if k[3]>0 and n.get("stor","no")!=b.get("stor","no"): flag+=" STORCHG"
    chg=(kind(b)!=kind(n)) or bd!=nd
    if chg or flag or "-v" in sys.argv:
        print(k,"| before",kind(b),bd,"| after",kind(n),nd,f"peak+{over:.1f}",flag)
