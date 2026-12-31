import csv,sys,re,collections
R=list(csv.DictReader(open(sys.argv[1])))
G=collections.defaultdict(dict)
for r in R:
    ex=dict(a.split('=') for a in r['extra'].split() if '=' in a)
    vn=r['tag'][1:-1]; ct=r['tag'][-1]
    k=(r['plant'],'c04' if r['prof']=='14' else 'c6',r['start'],ex['RX_FAULT_T'],ct,ex['RX_SEED'])
    try: c=float(r['cone'].split('/')[0])
    except: c=float('nan')
    G[k][vn]=(c,r['trip'],r['peakS'].split('/')[0])
vs=['base','ship']+sorted({v for d in G.values() for v in d}-{'base','ship'})
# per variant: max positive cone per plant/prog (worst) , count of rows > +0.35, rows > base+0.1
print('variant: rows, >+0.35, >base+0.1 (excluding refusals), worst cone')
for v in vs:
    n=b35=bb=0; w=-9
    for k,d in G.items():
        if v not in d or 'base' not in d or k[3]=='1' and k[4]=='1': continue
        c=max(d[v][0],0); n+=1; b0=max(d['base'][0],0)
        if c>0.35 and c>b0+0.1: b35+=1
        if c>b0+0.1: bb+=1
        w=max(w,c)
    print(v,n,b35,bb,'%+.2f'%w)
# worst rows
for v in vs[1:]:
    print('--',v,'rows over +0.35 or >base+0.1')
    seen=set()
    for k,d in sorted(G.items()):
        if v in d and 'base' in d and not(k[3]=='1' and k[4]=='1') and (max(d[v][0],0)>0.35 and max(d[v][0],0)>max(d['base'][0],0)+0.1):
            kk=k[:5]
            if kk in seen: continue
            seen.add(kk); print(k[:5],'base %+.2f %s | %s %+.2f %s'%(d['base'][0],d['base'][1],v,d[v][0],d[v][1]))
