# usage: python opt_sanity.py DIR TAG   (DIR holds b_*_zx.csv healthy traces and TAG_<plant>_z<z>.csv forced ones)
import csv,sys
D,TAG=sys.argv[1],sys.argv[2]
def load(n):
    return {int(float(x['t'])):x for x in csv.DictReader(open(D+'/'+n+'.csv'))}
print('plant,zone,peer,max shift of (zone minus peer) vs healthy C,at s,shift 1h after,shift 2h after,max |zone vs its own healthy| C,end state')
for plant,base,off in [('nom','base_nom',14000),('slow','base_slow',14000),('p15n','base_p15n',21000)]:
    b=load(base)
    for z in (0,1,2):
        r=load('%s_%s_z%d'%(TAG,plant,z)); peer={0:1,1:0,2:1}[z]
        ts=[t for t in sorted(set(b)&set(r)) if t>=off]
        f=lambda d,t,k:float(d[t]['s%d'%k])
        sh=[(t,(f(r,t,z)-f(r,t,peer))-(f(b,t,z)-f(b,t,peer)), f(r,t,z)-f(b,t,z)) for t in ts]
        mx=max(sh,key=lambda x:abs(x[1]))
        at=lambda dt:min(sh,key=lambda x:abs(x[0]-off-dt))[1]
        print('%s,%d,%d,%.0f,%d,%.0f,%.0f,%.0f,%s'%(plant,z,peer,mx[1],mx[0],at(3600),at(7200),max(abs(x[2]) for x in sh),'ran to %d s'%ts[-1]))
