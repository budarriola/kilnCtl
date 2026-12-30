import sys, re, collections
from atswrev2_analyze import *
ARM=int(sys.argv[1]) if len(sys.argv)>1 else 2
def T_of(k): return int(re.search(r'T(\d+)',k).group(1))
res={}
for nz in ('0.3','1.0'):
    hv=[]
    for st in ('main','lag'):
        rows=load('m_%s_n%s.csv'%(st,nz)); d=cycles(rows); meta={r['key']:r for r in rows}
        for key,zs in d.items():
            m=meta[key]
            if m['state']!='DONE' or 'relay measured' not in m['reason']: continue
            fr=[int(x) for x in m['fr'].split('/')] if m['fr'] else [0,1,0]; sf=sorted(fr); ratio=sf[2]/sf[1] if sf[1] else 0
            for z,cs in zs.items():
                for c in cs:
                    if c[0]>ARM and c[1]>=0: hv.append((c[1],st,key,z,c[0],round(ratio,2),c[5],c[4]))
    hv.sort()
    dv=[]
    d=cycles(load('m_drift_n%s.csv'%nz))
    for key,zs in d.items():
        m=re.search(r"top(\S+?)_T(\d+)_z(\d)_r(\S+)_at(\d+)",key); z=int(m.group(3)); at=int(m.group(5))
        for c in zs.get(z,[]):
            if c[2]>=at and c[1]>=0 and c[0]>ARM: dv.append((c[1],key,c[0],c[5],c[4]))
    dv.sort(reverse=True)
    print('noise',nz,'ARM',ARM)
    print('  healthy min',[(round(a[0],3),a[1],a[2][:36],a[3],a[4],'ratio',a[5]) for a in hv[:3]], 'n',len(hv))
    print('  healthy min ratio<=1.7',[(round(a[0],3)) for a in hv if a[5]<=1.7][:1],' <=2.0',[(round(a[0],3)) for a in hv if a[5]<=2.0][:1],'<=2.5',[(round(a[0],3)) for a in hv if a[5]<=2.5][:1])
    print('  healthy min T>1000',[round(a[0],3) for a in hv if T_of(a[2])>1000][:1])
    print('  drift max',[(round(a[0],3),a[1],a[2]) for a in dv[:3]],'n',len(dv),' T>1000 drift max',[round(a[0],3) for a in dv if '_T1000_' not in a[1]][:1])
    hm=hv[0][0]; dm=dv[0][0]; print('  geometric middle %.4f, healthy/thr %.2f, thr/drift %.2f'%((hm*dm)**.5, hm/((hm*dm)**.5), ((hm*dm)**.5)/dm))
