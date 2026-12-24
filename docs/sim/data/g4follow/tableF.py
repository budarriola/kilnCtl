import csv,sys,collections
REF={'brtf6slow':[1187,1189,1187],'brtf6nom':[1196,1225,1222],'p15n':[1215,1219,1218],'p15s':[1215,1216,1208]}
def load(p):
    r={}
    for x in list(csv.reader(open(p)))[1:]:
        r[x[0]]=dict(end=x[1],end_s=int(x[2]) if x[2] else 0,g=x[5],pk=[float(v) for v in x[6:9]],cone=[float(v) for v in x[9:12]],hours=x[12],follow=x[15] if len(x)>15 else '',nf=int(x[16]) if len(x)>16 and x[16] else 0)
    return r
def sc(c): return max(abs(v) for v in c)
d=load(sys.argv[1]); n=load(sys.argv[2])
chg=[k for k in d if (d[k]['end'],d[k]['end_s'],d[k]['pk'],d[k]['cone'])!=(n[k]['end'],n[k]['end_s'],n[k]['pk'],n[k]['cone'])]
by=collections.defaultdict(list)
for k in chg: by[k.split('|')[2]].append(k)
print('| class | rows | changed | within 0.35 cone every zone (dev -> new) | over-fired (dev -> new) | under-fired (dev -> new) | new end done | new fault g4 / g1 / other | improved / unchanged / worse | right zone followed |')
print('|---|---|---|---|---|---|---|---|---|---|')
tot=[0,0,0]
for c in sorted(set(k.split('|')[2] for k in d)):
    ks=by.get(c,[]); nrows=sum(1 for k in d if k.split('|')[2]==c)
    if not ks: print('| %s | %d | 0 | | | | | | | |'%(c,nrows)); continue
    def cl(x):
        co=x['cone']
        return 'ok' if all(abs(v)<=0.35 for v in co) else ('over' if max(co)>0.35 else 'under')
    dc=collections.Counter(cl(d[k]) for k in ks); nc=collections.Counter(cl(n[k]) for k in ks)
    ne=collections.Counter(n[k]['end'] if n[k]['end']!='fault' else 'f'+n[k]['g'] for k in ks)
    imp=unc=wor=0
    for k in ks:
        a,b=sc(d[k]['cone']),sc(n[k]['cone']); mxn,mxd=max(n[k]['cone']),max(d[k]['cone']); mnn,mnd=min(n[k]['cone']),min(d[k]['cone'])
        worse=(mxn>0.35 and mxn>mxd+0.35) or (mnn<mnd-0.35)
        if worse: wor+=1
        elif b<a-0.35: imp+=1
        else: unc+=1
    # right zone: row label zone vs follow zone
    rz=0
    for k in ks:
        z=k.split('|')[1]; f=n[k]['follow']
        if f and f.endswith(z): rz+=1
    tot[0]+=imp;tot[1]+=unc;tot[2]+=wor
    print('| %s | %d | %d | %d -> %d | %d -> %d | %d -> %d | %d | %d / %d / %d | %d / %d / %d | %d of %d |'%(c,nrows,len(ks),dc['ok'],nc['ok'],dc['over'],nc['over'],dc['under'],nc['under'],ne['done'],ne['fg4'],ne['fg1'],len(ks)-ne['done']-ne['fg4']-ne['fg1'],imp,unc,wor,rz,len(ks)))
print('totals improved/unchanged(changed rows)/worse',tot, 'unchanged rows', len(d)-len(chg))
# extremes
mo=max(chg,key=lambda k:max(n[k]['cone'])-max(d[k]['cone'])) if chg else None
if mo: print('largest over-fire increase', mo, 'dev max cone',max(d[mo]['cone']),'new',max(n[mo]['cone']))
def pkover(x,k):
    s=k.split('|')[0]; r=REF.get(s,[0,0,0]); return max(a-b for a,b in zip(x['pk'],r))
mk=max(chg,key=lambda k:pkover(n[k],k)); print('largest true peak above the healthy plan peak: new',mk,pkover(n[mk],k=mk),'dev',pkover(d[mk],mk))
mx=max(chg,key=lambda k:max(a-b for a,b in zip(n[k]['pk'],d[k]['pk']))); print('largest per-zone peak rise vs dev',mx,max(a-b for a,b in zip(n[mx]['pk'],d[mx]['pk'])))
print('overfired rows in dev (changed rows) %d, new %d'%(sum(1 for k in chg if max(d[k]['cone'])>0.35),sum(1 for k in chg if max(n[k]['cone'])>0.35)))
import statistics
fl=[n[k]['end_s']-d[k]['end_s'] for k in chg if n[k]['end']=='fault']
print('later guard (new fault, changed rows):',collections.Counter((n[k]['g']) for k in chg if n[k]['end']=='fault'), 'median delay s', statistics.median(fl) if fl else '', '(n=%d; the mean of the two middle values when n is even)'%len(fl))
