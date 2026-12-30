import sys, json, itertools
sys.path.insert(0,'C:/wt/logtune2_scratch')
import lt2run as L
G='C:/wt/logtune2_scratch/g/'
NOISE={'fall':{'KILN_TCNOISE_LEVEL':'2,8,1.5,7200,947,1'},'const5':{'KILN_TCNOISE_LEVEL':'2,5,5,0,947,1'}}
jobs=[]
def add(**k): jobs.append(k)
for st,br,pr,wit,var in itertools.product(['L','Ln','Lk','B'],['nom','low','high','asrun'],[14,15,16],[0,1],[0,1,2]):
    if wit and st in ('Ln','Lk'): continue
    add(tag=f'clean|{st}|{br}|{pr}|w{wit}|v{var}',gfile=G+st+'.txt',prof=pr,bracket=br,witness=bool(wit),variation=var)
for nz,st,br,pr,wit,var in itertools.product(NOISE,['L','Ln','B'],['nom','low','high'],[14,15,16],[0,1],[0,1,2]):
    if wit and st!='L': continue
    add(tag=f'noise_{nz}|{st}|{br}|{pr}|w{wit}|v{var}',gfile=G+st+'.txt',prof=pr,bracket=br,witness=bool(wit),variation=var,env=NOISE[nz])
for st,pr,wit,var in itertools.product(['L','Ln','B'],[14,15,16],[0,1],[0,1,2]):
    if wit and st!='L': continue
    add(tag=f'onezone|{st}|nom|{pr}|w{wit}|v{var}',gfile=G+st+'_oz.txt',prof=pr,bracket='nom',witness=bool(wit),variation=var,onezone=True)
print(len(jobs),flush=True)
res=L.pool(jobs)
json.dump(res,open('C:/wt/logtune2_scratch/out/main.json','w'))
print('done')
