import csv,statistics as S,re,sys
bf,tf=sys.argv[1],sys.argv[2]
b={ (r['plant'],r['cone'],r['pct'],r['extra']+';N='+r['noise']):r for r in csv.DictReader(open(bf))}
t={ (r['plant'],r['cone'],r['pct'],r['extra']+';N='+r['noise']):r for r in csv.DictReader(open(tf))}
def fz(k): return int(re.search(r'RX_FAULT_ZONE=(\d)',k[3]).group(1))
late=[];dfalse=[];lost=[];tonly=[];neither=0;same=0;early=0;both=0
for k,rb in b.items():
    rt=t[k]
    if rb['state']=='FAULT' and rt['state']=='FAULT':
        both+=1; d=int(rt['trip_s'])-int(rb['trip_s'])
        if d==0 and rb['trip_zone']==rt['trip_zone']: same+=1
        elif d<0: early+=1
        elif d>0:
            if int(rb['trip_zone'])!=fz(k): dfalse.append((d,k,rb['trip_s'],rb['trip_zone'],rt['trip_s'],rt['trip_zone']))
            else: late.append((d,k,rb['trip_s'],rt['trip_s'],rt['msg']))
    elif rb['state']=='FAULT':
        (dfalse if int(rb['trip_zone'])!=fz(k) else lost).append(('LOST',k,rb['trip_s'],rb['trip_zone'],rt['state'],rt['end_h'],rb['msg'][:50]))
    elif rt['state']=='FAULT': tonly.append(k)
    else: neither+=1
print('rows',len(b),'both found',both,'identical',same,'tip earlier',early,'neither',neither,'tip only',len(tonly))
ds=sorted(x[0] for x in late)
print('LATER, dev trip is the weld zone:',len(ds),'median',S.median(ds) if ds else '-','max',ds[-1] if ds else '-','p90',ds[int(len(ds)*.9)] if ds else '-')
for x in sorted(late,reverse=True)[:4]: print('  ',x[:4])
print('dev stopped on another zone (false trip) while the weld zone was welded:',len(dfalse))
for x in dfalse: print('  ',x)
print('LOST real:',lost)
