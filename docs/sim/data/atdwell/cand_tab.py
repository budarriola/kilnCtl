import csv
R=list(csv.DictReader(open('cand_all.csv')))
def f(x):
    try: return float(x)
    except: return None
idx={(r['cand'],r['bracket'],r['level']):r for r in R}
cands=['C1','C2','C3','C4','C5','C6','C7','C8','C9','C10']
out=[]
for lv in('default','cone6'):
  for c in cands:
    for br in('nom','low','high','asrun'):
        r=idx.get((c,br,lv)); b=idx.get(('C0',br,lv))
        if not r or not b: continue
        dh=f(r['end_h'])-f(b['end_h']); ddw=(int(r['dwell_s'])-int(b['dwell_s']))/60
        newref=[ '4' in (r['kind0']+r['kind1']+r['kind2']) and '4' not in (b['kind0']+b['kind1']+b['kind2'])][0]
        newacc=('4' in (b['kind0']+b['kind1']+b['kind2'])) and '4' not in (r['kind0']+r['kind1']+r['kind2'])
        dK=[]
        for z in range(3):
            a,bb=f(r.get('K%d'%z)),f(b.get('K%d'%z))
            dK.append('%+.1f'%(100*(a/bb-1)) if a and bb else 'na')
        dc=[]
        for n in('c04','c6','c10'):
            m=0; ok=False
            for z in('bot','mid','top'):
                a,bb=f(r.get(n+'_'+z)),f(b.get(n+'_'+z))
                if a is not None and bb is not None: m=max(m,abs(a-bb)); ok=True
            dc.append('%.2f'%m if ok else 'na')
        tr=sum(int(r.get(n+'_trips') or 0) for n in('c04','c6','c10'))
        out.append((lv,c,br,'%+.2f'%dh,'%+.0f'%ddw,'NEWREF' if newref else ('newacc' if newacc else ''),'/'.join(dK),'/'.join(dc),tr,int(r['trips'] or 0)))
print('level cand plant dhours ddwell_min flag dK%(b/m/t) max|dcone| c04/c6/c10 firing_trips at_trips')
for o in out: print(*o)
