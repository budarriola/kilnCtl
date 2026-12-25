import re,sys,math
def parse(f):
    rows={}
    cur=None
    for l in open(f):
        t,rest=l.split("|",1)[0]+"|"+l.split("|")[1],l.split("|",2)[2].strip()
        if rest.startswith("ATSWMAT"):
            m=re.match(r"ATSWMAT (\S+): first (\S+) state (\d) flags (0x\w+) reason \"(.*)\"",rest)
            cur=(t,m.group(1)); rows[cur]={"state":int(m.group(3)),"flags":m.group(4),"reason":m.group(5),"z":[]}
        elif rest.startswith("ATSWID"):
            if "not-done" in rest: continue
            m=re.match(r"ATSWID (\S+) z(\d) kind (\d) flags (0x\w+) kp (\S+) kpor (\S+) ti (\S+) tior (\S+) L (\S+) Ltrue (\S+) tu (\S+) tutrue (\S+) shkp (\S+) shti (\S+) tanl (\S+) luse (\S+)",rest)
            g=m.groups(); f=lambda x: float(x)
            rows[cur]["z"].append(dict(z=int(g[1]),kind=int(g[2]),flags=int(g[3],16),kp=f(g[4]),kpor=f(g[5]),ti=f(g[6]),tior=f(g[7]),L=f(g[8]),Lt=f(g[9]),tu=f(g[10]),tut=f(g[11]),shkp=f(g[12]),shti=f(g[13]),tanl=f(g[14]),luse=f(g[15])))
    return rows
def ratios(z):
    r=lambda a,b: a/b if b and not math.isnan(a) and not math.isnan(b) else float('nan')
    return dict(kp=r(z['kp'],z['kpor']),ti=r(z['ti'],z['tior']),L=r(z['L'],z['Lt']),tu=r(z['tu'],z['tut']),shkp=r(z['shkp'],z['kpor']),shti=r(z['shti'],z['tior']),tanl=r(z['tanl'],z['Lt']))
def bad(x): return any((not math.isnan(v)) and (v<0.5 or v>2.0) for v in x)
if __name__=="__main__":
    R=parse(sys.argv[1])
    for k,v in R.items():
        if not v["z"]: print(k,"state",v["state"],v["reason"][:60]); continue
        for z in v["z"]:
            q=ratios(z)
            print(k[0],k[1][:34].ljust(34),"z%d"%z['z'],"kind",z['kind'],"Kp %.2f Ti %.2f L %.2f Tu %.2f | tanL %.1f shKp %.2f shTi %.2f %s"%(q['kp'],q['ti'],q['L'],q['tu'],q['tanl'],q['shkp'],q['shti'],"BAD" if bad([q['kp'],q['ti'],q['L'],q['tu']]) else ""))
