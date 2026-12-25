from pp import parse
import sys
sel={'size_90min_3z':[('',2),('@fitfail',2)],'small_tau60_pwr1p5':[('@fitfail',3)],'small_tau30_pwr0p7':[('',1)],'size_20min_1z':[('',5)],'small_tau60_pwr0p7':[('',1)]}
for pr,l in sel.items():
    R={m:parse(f'tr/{pr}_{m}.txt') for m in 'cn'}
    for tag,seed in l:
        out=[]
        for m in 'cn':
            rows=R[m]
            for i,r in enumerate(rows):
                if r['who']=='M1' and r['tag']==tag and r['seed']==seed and not r['cone'] and rows[i+1]['who']=='ORACLE' and rows[i+2]['cone'] and rows[i+3]['cone']:
                    cm,co=rows[i+2],rows[i+3]
                    out.append((m,cm['cone_hi'],cm['cone_lo'],co['cone_hi'],co['cone_lo']))
                    break
        print(pr,tag or '-',seed,[(m,'M1 hi %+.3f lo %+.3f | ORC hi %+.3f lo %+.3f'%(a,b,c,d)) for m,a,b,c,d in out])
