import csv, sys
from atlib import *
R='C:/Users/budar/OneDrive/Desktop/kilnCtl/logs/kiln_runs/autotune_2026-12-25/readings.csv'
rows=list(csv.DictReader(open(R)))
ph=[(float(x['elapsed_s']),x['at_phase'],x.get('at_sub_phase')) for x in rows]
# first row where at_phase == 'dwell' / what values
vals=sorted(set(p for _,p,_ in ph)); print(vals)
t0=None
for t,p,s in ph:
    if p=='dwell' and t>25000: t0=t; break
print('real first dwell-phase row',t0)
def realtab(t0,T=948.5):
    out={}
    for x in rows:
        t=float(x['elapsed_s'])
        if t<t0 or t>t0+4*3600: continue
        k=int((t-t0)//1800)
        try: v=(float(x['z2_temp_c']),float(x['z1_temp_c']),float(x['z0_temp_c']),float(x['z2_duty']),float(x['z1_duty']),float(x['z0_duty']))
        except: continue
        out.setdefault(k,[]).append(v)
    return {k:[sum(c)/len(c) for c in zip(*v)] for k,v in out.items()}
rt=realtab(t0)
o=run(sys.argv[1],'nom','default')
s=[r for r in tl_rows(o) if r[1]==3]; st=s[0][0]
print('half-hour bins since settle start: real bot/mid/top offset (C), duty | sim bot/mid/top offset, duty')
for k in range(8):
    sim=[r for r in s if int((r[0]-st)//1800)==k]
    if not sim: continue
    sb=[sum(r[4][z]-948.5 for r in sim)/len(sim) for z in range(3)]; sd=[sum(r[5][z] for r in sim)/len(sim) for z in range(3)]
    rr=rt.get(k)
    if rr: print(k, ' real %+.1f %+.1f %+.1f | %.2f %.2f %.2f ' % (rr[0]-948.5,rr[1]-948.5,rr[2]-948.5,rr[3],rr[4],rr[5]), '| sim %+.1f %+.1f %+.1f | %.2f %.2f %.2f' % (*sb,*sd))
