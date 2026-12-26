import sys, json, itertools
sys.path.insert(0,'C:/wt/logtune2_scratch')
import lt2run as L
G='C:/wt/logtune2_scratch/g/'
base=open(G+'L.txt').read().splitlines()
base=[l for l in base if not l.startswith('RXPROF')]
profs={}
idx=100
def add(K,r,P,H,tag):
    global idx
    idx+=1
    profs[idx]=dict(K=K,r=r,P=P,H=H)
    base.append('RXPROF %d cone 29 xc 29 lpc 0 planf 0 n 2 | 150 %g 0 %g %g %g | q4 %s'%(idx,K,r,P,H,tag))
add(1112.79,60,1212.79,600,'ctl_h10')
for K,r,P,H in itertools.product((1000,1100),(60,100,150),(1170,1190,1212.79,1250),(600,3600,10800)):
    add(K,r,P,H,'K%g_r%g_P%g_H%g'%(K,r,P,H))
# full-power climb probes
idx_fp=900
base.append('RXPROF %d cone 29 xc 29 lpc 0 planf 0 n 1 | 300 1330 0 | fullpower'%idx_fp)
open(G+'Lq4.txt','w').write('\n'.join(base)+'\n')
json.dump(profs,open('out/q4_profs.json','w'))
jobs=[]
for br in ('nom','high','low','asrun'):
    for pi in profs:
        jobs.append(dict(tag=f'q4|L|{br}|{pi}|w0|v0',gfile=G+'Lq4.txt',prof=pi,bracket=br,variation=0))
    for pi,p in profs.items():
        if p['K'] in (1000,1112.79) and p['r'] in (60,100) and p['P'] in (1190,1212.79) and p['H'] in (600,3600):
            for v in (1,2): jobs.append(dict(tag=f'q4|L|{br}|{pi}|w0|v{v}',gfile=G+'Lq4.txt',prof=pi,bracket=br,variation=v))
    for v in range(6):
        jobs.append(dict(tag=f'fp|L|{br}|{idx_fp}|w0|v{v}',gfile=G+'Lq4.txt',prof=idx_fp,bracket=br,variation=v,env={'RX_MAX_H':'40'}))
print(len(jobs),flush=True)
res=L.pool(jobs)
json.dump(res,open('out/q4.json','w'))
print('done')
