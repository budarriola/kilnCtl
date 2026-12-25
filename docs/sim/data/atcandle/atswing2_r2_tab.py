import re,math,collections,sys
from ana import ratios,bad
exec(open("ana2.py").read()) if False else None
def parse2(f):
    rows={}; cur=None
    for l in open(f):
        a=l.rstrip("\n").split("|",2)
        tag=a[0]+"|"+a[1]; rest=a[2]
        if rest.startswith("ATSWMAT"):
            m=re.match(r"ATSWMAT (\S+): first (\S+) state (\d) flags (0x\w+) reason \"(.*)\"",rest)
            cur=(tag,m.group(1)); rows[cur]={"first":[float(x) for x in m.group(2).split("/")],"state":int(m.group(3)),"flags":m.group(4),"reason":m.group(5),"z":[]}
        elif rest.startswith("ATSWID") and "not-done" not in rest:
            m=re.match(r"ATSWID (\S+) z(\d) kind (\d) flags (0x\w+) kp (\S+) kpor (\S+) ti (\S+) tior (\S+) L (\S+) Ltrue (\S+) tu (\S+) tutrue (\S+) shkp (\S+) shti (\S+) tanl (\S+) luse (\S+)",rest)
            g=m.groups(); f_=float
            rows[cur]["z"].append(dict(z=int(g[1]),kind=int(g[2]),flags=int(g[3],16),kp=f_(g[4]),kpor=f_(g[5]),ti=f_(g[6]),tior=f_(g[7]),L=f_(g[8]),Lt=f_(g[9]),tu=f_(g[10]),tut=f_(g[11]),shkp=f_(g[12]),shti=f_(g[13]),tanl=f_(g[14]),luse=f_(g[15])))
    return rows
R=parse2("ids_healthy.txt"); R.update(parse2("ids_matrix.txt"))
def fmt(x): return "nan" if math.isnan(x) else ("%.2f"%x)
lines=[]
nbad=0; nrun=0; stats=collections.Counter()
for (tag,row),v in sorted(R.items()):
    if not v["z"]: continue
    nrun+=1
    runbad=False
    for z in v["z"]:
        q=ratios(z); win=z['tu']/300.0 if not math.isnan(z['tu']) else float('nan')
        b=bad([q['kp'],q['ti'],q['L'],q['tu']]) ; runbad|=b
        lines.append("| %s | %s | z%d | %s | %s | %s | %s | %s | %s | %s | %s | %s |"%(tag,row,z['z'],"FULL" if z['kind']==1 else "QUICK" if z['kind']==3 else "REF",fmt(q['kp']),fmt(q['ti']),"-",fmt(q['L']),fmt(q['tu']),fmt(win),fmt(q['shkp']),fmt(q['shti']) ,))
        if b: lines[-1]+=" BAD"
    stats["runs_bad" if runbad else "runs_ok"]+=1
print(nrun, stats)
open("tab.md","w").write("\n".join(lines))
