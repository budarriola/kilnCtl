import sys, json, itertools, os
sys.path.insert(0,'<scratch>')
import lt2run as L
G='<scratch>/g/'
# noise: zone index in sim order (2 = top of three; 0 = the one-zone plant's only zone)
def noises(z):
    return {'none':{}, 'fall':{'KILN_TCNOISE_LEVEL':f'{z},8,1.5,7200,947,1'}, 'c5':{'KILN_TCNOISE_LEVEL':f'{z},5,5,1,947,1'}, 'c8':{'KILN_TCNOISE_LEVEL':f'{z},8,8,1,947,1'}}
jobs=[]
def add(**k): jobs.append(k)
which = sys.argv[1]
outf = sys.argv[2]
if which == 'main':
    for plant,st,pr,nz,flt in itertools.product(['3z','1z'],['L','B'],[14,15],['none','fall','c5','c8'],['on','off']):
        if plant=='1z' and False: pass
        zone = 2 if plant=='3z' else 0
        seeds = [1] if nz=='none' else [1,2]
        for sd in seeds:
            env = dict(noises(zone)[nz])
            if 'KILN_TCNOISE_LEVEL' in env: env['KILN_TCNOISE_LEVEL'] = env['KILN_TCNOISE_LEVEL'].rsplit(',',1)[0] + f',{sd}'
            env['_zone'] = zone
            if flt == 'off': env['RX_TCFILT_OFF'] = '1'
            if plant=='1z': add(tag=f'{plant}|{st}|{pr}|{nz}|s{sd}|{flt}', gfile=G+st+'_oz.txt', prof=pr, bracket='nom', onezone=True, env=env)
            else: add(tag=f'{plant}|{st}|{pr}|{nz}|s{sd}|{flt}', gfile=G+st+'.txt', prof=pr, bracket='nom', env=env)
elif which == 'seeds':
    for plant,pr,nz,sd,flt in itertools.product(['1z','3z'],[14,15],['fall','c5','c8'],[1,2,3,4,5,6],['on','off']):
        if plant=='3z' and pr==15: continue
        zone = 2 if plant=='3z' else 0
        env = dict(noises(zone)[nz]); env['KILN_TCNOISE_LEVEL'] = env['KILN_TCNOISE_LEVEL'].rsplit(',',1)[0] + f',{sd}'; env['_zone']=zone
        if flt=='off': env['RX_TCFILT_OFF']='1'
        if plant=='1z': add(tag=f'{plant}|L|{pr}|{nz}|s{sd}|{flt}', gfile=G+'L_oz.txt', prof=pr, bracket='nom', onezone=True, env=env)
        else: add(tag=f'{plant}|L|{pr}|{nz}|s{sd}|{flt}', gfile=G+'L.txt', prof=pr, bracket='nom', env=env)
elif which == 'fault':
    for st in ['L']:
        for fault,extra in [('dead',{}),('frozen',{}),('slide',{'RX_SLIDE_CPM':'3'}),('tcstep',{})]:
            for nz in ['c8']:
                for flt in ['on','off']:
                    env = dict(noises(2)[nz]); env['_zone']=2; env['RX_FAULT']=fault; env['RX_FAULT_AT']='900'; env.update(extra)
                    if flt=='off': env['RX_TCFILT_OFF']='1'
                    add(tag=f'3z|{st}|15|{nz}|{fault}|{flt}', gfile=G+st+'.txt', prof=15, bracket='nom', env=env)
print(len(jobs),flush=True)
res=L.pool(jobs, workers=int(os.environ.get('MX_WORKERS','10')))
json.dump(res,open(outf,'w'))
print('done')
