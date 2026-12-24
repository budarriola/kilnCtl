import csv,sys,collections
def load(p):
    r={}
    for x in list(csv.reader(open(p)))[1:]:
        r[x[0]]=dict(end=x[1],end_s=int(x[2]) if x[2] else 0,inj=x[3],ft=x[4],g=x[5],pk=[float(v) for v in x[6:9]],cone=[float(v) for v in x[9:12]],hours=x[12],fs=x[13],rel=x[14],follow=x[15] if len(x)>15 else '',nf=int(x[16]) if len(x)>16 and x[16] else 0)
    return r
def cls(c):
    if all(abs(v)<=0.35 for v in c): return 'ok'
    if any(v>0.35 for v in c): return 'over'
    return 'under'
d=load(sys.argv[1]); n=load(sys.argv[2]); out=len(sys.argv)>3
chg=[k for k in d if (d[k]['end'],d[k]['end_s'],d[k]['pk'],d[k]['cone'])!=(n[k]['end'],n[k]['end_s'],n[k]['pk'],n[k]['cone'])]
print('rows',len(d),'changed',len(chg),'followed(any row)',sum(1 for k in n if n[k]['nf']>0))
bycls=collections.defaultdict(list)
for k in chg: bycls[k.split('|')[2]].append(k)
allf=collections.Counter(k.split('|')[2] for k in n if n[k]['nf']>0)
print('followed by class',dict(allf))
mo=max(max(n[k]['cone']) for k in n); md=max(max(d[k]['cone']) for k in d)
print('max cone over (any row) dev %.2f proto %.2f'%(md,mo))
for c,ks in sorted(bycls.items()):
    cc=collections.Counter(cls(n[k]['cone']) for k in ks); dc=collections.Counter(cls(d[k]['cone']) for k in ks)
    ends=collections.Counter((n[k]['end'],n[k]['g']) for k in ks)
    print('\n%s changed %d: proto cones %s | dev cones %s | proto ends %s'%(c,len(ks),dict(cc),dict(dc),dict(ends)))
    if out:
        for k in ks:
            a,b=d[k],n[k]
            print('  %s dev %s %ds %s pk%s cone%s || new %s %ds %s pk%s cone%s follow %s'%(k,a['end'],a['end_s'],a['g'],[int(v) for v in a['pk']],a['cone'],b['end'],b['end_s'],b['g'],[int(v) for v in b['pk']],b['cone'],b['follow']))
