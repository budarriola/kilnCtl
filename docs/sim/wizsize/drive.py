import subprocess, os, re, sys, json
EXE=os.environ.get("FH_EXE", r"C:\wt\wizsize_out\b1\kilnctl_host_tests_sim_at_e3q.exe")
def run(env_extra, only=None, seeds=10, fire=0, set_=None):
    env=dict(os.environ)
    for k in list(env):
        if k.startswith('KILN_FH') or k.startswith('KILN_E3Q'): del env[k]
    env.update({'KILN_E3Q_SEEDS':str(seeds),'KILN_E3Q_FIRE':str(fire),'KILN_FH_PRINT':'1','KILN_E3Q_TABLE':'1'})
    if only: env['KILN_E3Q_ONLY']=only
    if set_: env['KILN_E3Q_SET']=set_
    env.update({k:str(v) for k,v in env_extra.items()})
    r=subprocess.run([EXE],env=env,capture_output=True,text=True,errors='ignore')
    return r.stdout
def parse(out, nseeds):
    lines=out.splitlines()
    try:
        a=next(i for i,l in enumerate(lines) if 'E3Q set ' in l)
    except StopIteration: return []
    b=next((i for i,l in enumerate(lines) if i>a and 'E3Q acceptance coverage' in l),len(lines))
    reg=lines[a:b]
    tick=[];fh=[]
    for l in reg:
        m=re.match(r'\s+(\S+): ticks=(\d+) \(([\d.]+) h\) state=(\d+) flags=(\S+)',l)
        if m: tick.append((m.group(1),int(m.group(2)),float(m.group(3)),int(m.group(4)),m.group(5)))
        m=re.match(r'\s+FH BU rate ([\d.]+) over (\S+)',l)
        if m: fh.append((float(m.group(1)),float(m.group(2))))
    runs=[]
    cnt={}
    ab={}
    for l in reg:
        m=re.search(r'E3Q run (\S+) seed (\d+): ABORTED by the bring-up mirror guard (g\d) at (\d+) s',l)
        if m and '@' not in m.group(1): ab[(m.group(1),int(m.group(2)))]=(m.group(3),int(m.group(4)))
    for j,t in enumerate(tick):
        n=t[0]; cnt[n]=cnt.get(n,0)+1
        if cnt[n]>nseeds: continue
        over=fh[j][1] if j<len(fh) else None
        runs.append(dict(name=n,seed=cnt[n],hours=t[2],state=t[3],flags=t[4],over=over,abort=ab.get((n,cnt[n]))))
    return runs
if __name__=='__main__':
    out=run({}, only=sys.argv[1] if len(sys.argv)>1 else None, seeds=2)
    for r in parse(out,2): print(r)
