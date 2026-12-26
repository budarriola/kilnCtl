import sys, json, itertools
sys.path.insert(0,'C:/wt/logtune2_scratch')
import lt2run as L
G='C:/wt/logtune2_scratch/g/'
NOISE={'fall':{'KILN_TCNOISE_LEVEL':'2,8,1.5,7200,947,1'},'const5':{'KILN_TCNOISE_LEVEL':'2,5,5,0,947,1'}}
jobs=[]
def add(**k): jobs.append(k)
# W: clean + noise, 3 variations
for st,br,pr,var in itertools.product(['W'],['nom','low','high','asrun'],[14,15,16],[0,1,2]):
    add(tag=f'clean|{st}|{br}|{pr}|w0|v{var}',gfile=G+st+'.txt',prof=pr,bracket=br,variation=var)
for nz,st,br,pr,var in itertools.product(NOISE,['W'],['nom','low','high'],[14,15,16],[0,1,2]):
    add(tag=f'noise_{nz}|{st}|{br}|{pr}|w0|v{var}',gfile=G+st+'.txt',prof=pr,bracket=br,variation=var,env=NOISE[nz])
# one-zone scaled and W
for st,pr,var in itertools.product(['Lz3'],[14,15,16],[0,1,2]):
    add(tag=f'onezone|{st}|nom|{pr}|w0|v{var}',gfile=G+st+'_oz.txt',prof=pr,bracket='nom',variation=var,onezone=True)
# more seeds, cone 6 noise, L B W Ln? (Ln excluded)
for nz,st,br,var in itertools.product(NOISE,['L','B','W'],['nom','low','high'],range(3,9)):
    add(tag=f'noise_{nz}|{st}|{br}|15|w0|v{var}',gfile=G+st+'.txt',prof=15,bracket=br,variation=var,env=NOISE[nz])
for st,br,var in itertools.product(['L','B','W'],['nom','low','high'],range(3,9)):
    add(tag=f'clean|{st}|{br}|15|w0|v{var}',gfile=G+st+'.txt',prof=15,bracket=br,variation=var)
    add(tag=f'clean|{st}|{br}|14|w0|v{var}',gfile=G+st+'.txt',prof=14,bracket=br,variation=var)
print(len(jobs),flush=True)
res=L.pool(jobs)
json.dump(res,open('out/ext.json','w')); print('done')
