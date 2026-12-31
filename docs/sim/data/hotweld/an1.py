import csv,sys,re,collections
f=sys.argv[1]
R=list(csv.DictReader(open(f)))
def key(r):
    ex=dict(a.split('=') for a in r['extra'].split() if '=' in a)
    kind='hot%s@%ss'%(r['start'],ex['RX_FAULT_T']) if r['tag'][0]=='H' else 'cold@%sC'%ex['RX_FAULT_AT']
    return (r['plant'],'cone04' if r['prof']=='14' else 'cone6',kind,'ct' if r['tag'][1]=='1' else 'noct')
G=collections.defaultdict(list)
for r in R:
    c=r['cone'].split('/')[0] if r['cone'] else ''
    try: c=float(c)
    except: c=None
    tr=r['trip']; m=re.search(r'@(\d+)',tr or '')
    G[key(r)].append((c,int(m.group(1)) if m else None,r['fin'],r['refused']))
print('plant,prog,case,sensor,n,cone min/max,trip s (min..max, none count)')
for k in sorted(G):
    v=G[k]; cs=[x[0] for x in v if x[0] is not None]; ts=[x[1] for x in v if x[1] is not None]
    print(','.join(k),len(v),'%+.2f/%+.2f'%(min(cs),max(cs)) if cs else '-', ('%d..%d'%(min(ts),max(ts)) if ts else 'none')+' (nt %d)'%(len(v)-len(ts)), sep=',')
