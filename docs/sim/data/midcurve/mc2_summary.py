import json,sys,collections
def load(f): return [json.loads(l) for l in open(f)]
for f,tag in (("mc2_fire_dev.jsonl","dev (origin/dev executor)"),("mc2_fire_leadb3.jsonl","leadb3 executor")):
    g=collections.defaultdict(list)
    for r in load(f):
        k=r["name"].split("|"); lv=k[2]
        if lv in ("022","018"): continue
        g[(r["cl"],k[5].split("@")[1],k[5].split("@")[0])].append(r)
    print("==",tag)
    print("cone supply cand      n reach over  hours(reach) hours(not reach)")
    for (cl,p,c),rs in sorted(g.items()):
        def reach(r): e=r.get("cone_err"); return bool(e) and r.get("finished")==1 and min(e)>-1.0 and max(e)<=0.35
        def over(r): e=r.get("cone_err"); return bool(e) and max(e)>0.35
        a=[r["total_h"] for r in rs if reach(r)]; b=[r["total_h"] for r in rs if not reach(r) and r.get("total_h")]
        print("%-4s %-4s %-14s %2d %3d %3d  %s  %s"%(cl,p,c,len(rs),len(a),sum(over(r) for r in rs),("%.1f..%.1f"%(min(a),max(a))) if a else "-",("%.1f..%.1f"%(min(b),max(b))) if b else "-"))
