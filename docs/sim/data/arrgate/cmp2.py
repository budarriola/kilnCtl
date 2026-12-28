import csv, sys
def load(f): return {(r['plant'],r['cone'],r['hold'],r['pwr'],r['event']): r for r in csv.DictReader(open(f))}
a, b = load(sys.argv[1]), load(sys.argv[2]); verbose = '-v' in sys.argv
def cones(r):
    try: return [float(r['cone_'+k]) for k in 'bmt']
    except: return None
def st(r):
    if r['refused']: return 'REF'
    if r['flt']=='1': return 'FAULT'
    if r['fin']=='1': return 'ok'
    return 'UNFIN'
def zl(r):  # zones that count: a one-zone kiln has only the first value
    c = cones(r); return c[:1] if r['zones']=='1' else c
n=same=0; ov=[0,0]; un=[0,0]; rows_ov=[0,0]; rows_un=[0,0]; worse=[]; faults=[]; spread=[[],[]]; ident_list=[]
for k in sorted(a):
    if k not in b: continue
    ra, rb = a[k], b[k]; n+=1
    ident = all(ra[c]==rb[c] for c in ('end_h','fin','flt','cone_b','cone_m','cone_t'))
    if ident: same+=1
    if st(ra)=='ok' and st(rb)!='ok': faults.append((k, st(rb), rb['trip']))
    if st(ra)!='ok' or st(rb)!='ok': continue
    ca, cb = zl(ra), zl(rb)
    if not ca or not cb: continue
    for i,c in enumerate((ca,cb)):
        ov[i]+=sum(x>0.35 for x in c); un[i]+=sum(x<-0.35 for x in c); rows_ov[i]+= any(x>0.35 for x in c); rows_un[i]+= any(x<-0.35 for x in c); spread[i].append(max(c)-min(c))
    wa, wb = max(abs(x) for x in ca), max(abs(x) for x in cb)
    if wb > wa + 0.1: worse.append((k, ca, cb, round(wb-wa,2), rb['arrwait'], rb['hhend'], rb['wzmask']))
print('rows both finished; compared %d, bit-identical %d' % (n, same))
print('zones > +0.35: base %d new %d | rows > +0.35: base %d new %d' % (ov[0], ov[1], rows_ov[0], rows_ov[1]))
print('zones < -0.35: base %d new %d | rows < -0.35: base %d new %d' % (un[0], un[1], rows_un[0], rows_un[1]))
if spread[0]: print('mean spread (max-min zone): base %.2f new %.2f' % (sum(spread[0])/len(spread[0]), sum(spread[1])/len(spread[1])))
print('newly not finished:', faults)
print('rows whose worst zone error grew by more than 0.1 cone: %d' % len(worse))
for w in worse: print('  ', w[0], 'base', w[1], 'new', w[2], 'delta', w[3], 'arrwait', w[4], 'hhend', w[5], 'wzmask', w[6])
if '-u' in sys.argv:
    print('rows where a zone crosses below -0.35 (new only):')
    for k in sorted(a):
        if k in b and st(a[k])=='ok' and st(b[k])=='ok':
            ca, cb = zl(a[k]), zl(b[k])
            if ca and cb and any(y<-0.35 and x>=-0.35 for x,y in zip(ca,cb)): print('  ', k, ca, '->', cb)
