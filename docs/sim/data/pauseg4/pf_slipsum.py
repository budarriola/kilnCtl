import csv,sys,collections
def load(f): return list(csv.DictReader(open(f)))
def mx(c):
    try: v=[float(x) for x in c.split('/') if x not in ('-inf','+inf')]; return max(v) if v else None
    except: return None
files=dict(zip(sys.argv[1::2],sys.argv[2::2]))
rows={k:load(v) for k,v in files.items()}
base=None
keys=[]
for r in rows[list(rows)[0]]:
    if r['level']=='900': keys.append((r['plant'],r['prof'],r['fault']))
print('plant prof slip | '+' | '.join(rows))
nop={ (r['plant'],r['prof'],r['fault']):r for r in rows[list(rows)[0]] if r['level']=='nopause'}
def desc(r):
    c=mx(r['cone']); tr=r['trip_guard'] or ''
    if r['flt']=='1': return 'FAULT %s +%smin cone%s'%(tr,r['min_after_resume'] or '', r['cone'].split('/')[0] if r['cone'] else '')
    return 'fin cone %s S %s'%(c,r['peakS'])
for k in keys:
    out=[]
    for n,rs in rows.items():
        r=[x for x in rs if (x['plant'],x['prof'],x['fault'],x['level'])==(k[0],k[1],k[2],'900')][0]
        out.append(desc(r))
    out.append('nopause: '+desc(nop[k]))
    print(k,' | '.join(out))
