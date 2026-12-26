from mk import *
import json
rows=json.load(open('C:/wt/logtune_scratch/tab_rows.json'))
base=[r for r in rows if r['win']=='1000_1150' and r['mode']=='on' and r['smooth']==30 and r['tamb']==23.8][0]['res']
def zdict(r):
    return dict(kp=r['Kp'],ki=r['Ki'],kd=0.0,k=r['K'],tau=r['tau'],dead=r['ff_L'],fit_t=948.5,fit_a=23.8,alpha=r['alpha'],beta=r['beta'],tamb=23.8,tlo=717.2,thi=948.5)
# harness order 0 bottom 1 mid 2 top ; res order 0 top 1 mid 2 bottom
zones=[zdict(base[2]),zdict(base[1]),zdict(base[0])]
write('logset.txt',zones)
# log set without model (gains only)
zn=[dict(kp=z['kp'],ki=z['ki'],kd=0.0) for z in zones]; write('logset_nomodel.txt',zn)
today=[dict(kp=0.0371,ki=1e-4,kd=0.7476)]*3; write('today.txt',today)
