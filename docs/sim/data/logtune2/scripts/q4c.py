import sys, json, itertools
sys.path.insert(0,'C:/wt/logtune2_scratch')
import lt2run as L
G='C:/wt/logtune2_scratch/g/'
base=[l for l in open(G+'L.txt').read().splitlines() if not l.startswith('RXPROF')]
profs={}; idx=300
for P,H in itertools.product((1165,),(10800,12600)):
    idx+=1; profs[idx]=dict(K=1100,r=60,P=P,H=H)
    base.append('RXPROF %d cone 29 xc 29 lpc 0 planf 0 n 2 | 150 1100 0 60 %g %g | q4c P%g H%g'%(idx,P,H,P,H))
open(G+'Lq4c.txt','w').write('\n'.join(base)+'\n')
json.dump(profs,open('out/q4c_profs.json','w'))
jobs=[dict(tag=f'q4c|L|{br}|{pi}|w0|v{v}',gfile=G+'Lq4c.txt',prof=pi,bracket=br,variation=v) for br in ('nom','high','low','asrun') for pi in profs for v in (0,1,2)]
print(len(jobs),flush=True)
json.dump(L.pool(jobs),open('out/q4c.json','w')); print('done')
