from scen import *
import scen, json
scen.TAMB=23.8
rows=json.load(open('tab_rows.json'))
base=[r for r in rows if r['win']=='1000_1150' and r['mode']=='on' and r['smooth']==30 and r['tamb']==23.8][0]['res']
allr=[r['res'] for r in rows]
# extremes: add engine-fit extrapolation u for bottom (0.904) and the low/high of each
ext=[]
for ut,um,ub in [(0.775,0.336,0.829),(0.812,0.369,0.846),(0.786,0.334,0.904),(0.790,0.332,0.827)]:
    for sm in (6,30,60):
        CPC.clear(); ext.append(result([ut,um,ub],sm,'on'))
allr+=ext
keys=['u','K','w','kprime','tau','alpha','beta','Kp','Ti','Ki','L_use','ff_L','L_tan','loop','kp_span']
out=[]
for z,name in ((0,'top'),(1,'middle'),(2,'bottom')):
    for k in keys:
        v=[r[z][k] for r in allr if r[z][k] is not None]
        out.append((name,k,base[z][k],min(v),max(v)))
        print('%-7s %-8s base %.5g  min %.5g  max %.5g'%(name,k,base[z][k],min(v),max(v)))
json.dump(out,open('final_ranges.json','w'))
