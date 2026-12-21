import os,re,sys,json
os.environ['FH_EXE']=r"C:\wt\firstheat_6hdtyb_out3\kilnctl_host_tests_sim_at_e3q.exe"
from drive import run
def region(out):
    ls=out.splitlines(); a=next(i for i,l in enumerate(ls) if 'E3Q set ' in l)
    b=next((i for i,l in enumerate(ls) if i>a and 'E3Q acceptance coverage' in l),len(ls)); return ls[a:b]
def collect(env,seeds,set_=None,fire=1):
    out=run(env,seeds=seeds,fire=fire,set_=set_); ls=region(out)
    rows={}; cur=[]
    for l in ls:
        m=re.match(r'\s+FH GAIN z(\d) Kp (\S+) Ti (\S+)',l)
        if m: cur.append((m.group(2),m.group(3)))
        m=re.match(r'\s+E3Q run (\S+) seed (\d+): state (\d) flags \S+ ticks \d+ \(([\d.]+) h\)',l)
        if m and '@' not in m.group(1):
            rows.setdefault(m.group(1),{}).setdefault(int(m.group(2)),{})['h']=float(m.group(4)); rows[m.group(1)][int(m.group(2))]['st']=int(m.group(3))
        m=re.match(r"\s+(\S+): ticks=.*",l)
        m=re.match(r'\s+E3Q fire (\S+) seed (\d+) T_test \d+: M1 over ([\d.]+) under ([\d.]+) .*settle (\d+) s',l)
        if m: rows.setdefault(m.group(1),{}).setdefault(int(m.group(2)),{}).update(over=float(m.group(3)),under=float(m.group(4)),settle=int(m.group(5)))
    # gains: pair by order with fire lines is fragile; collect first gain triple per seed order
    return rows,out
if __name__=='__main__':
    cfgs={'base':{}, 'p120x2':{"KILN_FH_PROBE":120,"KILN_FH_X":2.0}, 'p120x1':{"KILN_FH_PROBE":120,"KILN_FH_X":1.0}}
    res={}
    for k,e in cfgs.items():
        for st in (None,'owner'):
            rows,out=collect(dict(e,KILN_FH_PRINT=1),5 if st is None else 3,set_=st)
            res[(k,st)]=(rows,out)
            open(f'out_{k}_{st}.txt','w').write(out)
    import pickle; pickle.dump({k:v[0] for k,v in res.items()},open('slow.pkl','wb'))
    print('done')
