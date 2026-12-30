import csv,collections,sys
rows=list(csv.DictReader(open(sys.argv[1])))
runs=collections.defaultdict(list)
for r in rows: runs[r['key']].append(r)
print(len(runs),'runs')
for cap in ('0','2','1'):
    ks=[k for k in runs if k.endswith('_cap'+cap)]
    reach=[k for k in ks if any(x['cyc'] for x in runs[k])]
    judged=[x for k in reach for x in runs[k] if int(x['cyc'])>2 and float(x['Ah'])>=0]
    binding=[k for k in reach if any(x['cap']=='1' for x in runs[k])]
    jb=[x for k in binding for x in runs[k] if int(x['cyc'])>2 and float(x['Ah'])>=0]
    st=collections.Counter(runs[k][0]['state'] for k in ks)
    print('cap',cap,'runs',len(ks),'reach relay',len(reach),'cap binding',len(binding),dict(st))
    for nm,j in (('all',judged),('binding',jb)):
        if j:
            m=min(j,key=lambda x:float(x['Ah']))
            print('  ',nm,'cycles',len(j),'min A/h %.3f'%float(m['Ah']),m['key'],'zone',m['zone'],'cyc',m['cyc'],'d',m['d'],'dmax',m['dmax'])
    if jb:
        by=collections.Counter(k.split('_n')[-1].split('_')[0] for k in binding); print('   binding by noise',dict(by))
        lo=sorted(float(x['Ah']) for x in jb)[:5]; print('   5 smallest binding',lo)
        print('   d range binding',min(float(x['dmax']) for x in jb),max(float(x['dmax']) for x in jb))
