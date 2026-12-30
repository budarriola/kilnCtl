from scen import *
import itertools, json
U=lambda h,m,d=26: ts(D,h,m,d)
wins={'1000_1150':(U(10,0),U(11,50)),'1000_1124':(U(10,0),U(11,24)),'0952_1150':(U(9,52),U(11,50)),'0824_0934+0952_1041':None,'1024_1124':(U(10,24),U(11,24)),'0824_1041':(U(8,24),U(10,41))}
def wmean(w,mode,z):
    if w is None:
        g1=grid(U(8,24),U(9,34)); g2=grid(U(9,52),U(10,41)); g=np.concatenate([g1,g2])
    else: g=grid(*w)
    if mode=='on': x=zs(f'z{z}_on',g)
    else: x=np.clip(zs(f'z{z}_ct',g)/{0:13.4,1:13.9,2:14.5}[z],0,1)
    return float(np.nanmean(x))
rows=[]
for wn,w in wins.items():
  for mode in ('on','ct'):
    us=[wmean(w,mode,z) for z in range(3)]
    for sm in (6,30,60):
      for tamb in (22.8,23.8,24.8):
        globals()['TAMB']=tamb; import scen; scen.TAMB=tamb
        CPC.clear()
        try: res=result(us,sm,mode)
        except Exception as e: print('err',e); continue
        rows.append(dict(win=wn,mode=mode,smooth=sm,tamb=tamb,res=res))
json.dump(rows,open('tab_rows.json','w'),default=float)
import collections
keys=['u','K','w','kprime','tau','alpha','beta','Kp','Ti','Ki','L_use','ff_L','loop']
for z,name in ((0,'top'),(1,'mid'),(2,'bottom')):
    print(name)
    for k in keys:
        v=[r['res'][z][k] for r in rows if r['res'][z][k] is not None]
        base=[r['res'][z][k] for r in rows if r['win']=='1000_1150' and r['mode']=='on' and r['smooth']==30 and r['tamb']==23.8][0]
        print('  %-7s base %.5g  min %.5g  max %.5g'%(k,base if base is not None else float('nan'),min(v),max(v)))
