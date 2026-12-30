import csv,sys
b={ (r['plant'],r['cone'],r['hold'],r['pwr'],r['event']):r for r in csv.DictReader(open(sys.argv[1]))}
n={ (r['plant'],r['cone'],r['hold'],r['pwr'],r['event']):r for r in csv.DictReader(open(sys.argv[2]))}
def cs(r):
    try: return [float(r['cone_'+k]) for k in 'bmt']
    except: return []
bad=0;chg=0
for k in sorted(b):
    if k not in n: print('missing',k); continue
    x,y=b[k],n[k]
    cb,cn=cs(x),cs(y)
    hot=any(c2-c1>0.02 for c1,c2 in zip(cb,cn)) if len(cb)==len(cn) else False
    nf = y['flt']=='1' and x['flt']!='1'
    same = all(x[c]==y[c] for c in ('end_h','fin','flt','cone_b','cone_m','cone_t'))
    if not same: chg+=1
    if hot or nf: bad+=1
    if not same or hot or nf: print(('HOT ' if hot else '')+('NEWFAULT ' if nf else ''),k,'base',x['end_h'],x['fin'],x['flt'],x['cone_b'],x['cone_m'],x['cone_t'],'| new',y['end_h'],y['fin'],y['flt'],y['cone_b'],y['cone_m'],y['cone_t'])
print('rows',len(b),'changed',chg,'hotter/newfault',bad)
