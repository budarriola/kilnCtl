import csv,sys
def L(f): return {(r['plant'],r['extra'].split(';G3O')[0]):r for r in csv.DictReader(open(f))}
b=L(sys.argv[1]); c=L(sys.argv[2])
same=lost=late=early=0
for k,rb in b.items():
    rc=c.get(k); 
    if not rc: continue
    tb=rb['trip_s'];tc=rc['trip_s']
    if rb['state']=='FAULT' and rc['state']!='FAULT': lost+=1; print('LOST',k,rb['guard'],tb,rc['state'],rc['end_h'])
    elif rb['state']=='FAULT':
        d=int(tc)-int(tb)
        if d==0 and rb['guard']==rc['guard']: same+=1
        else: late+=d>0; early+=d<0; print('DIFF',k,rb['guard'],tb,'->',rc['guard'],tc,d)
    elif rc['state']=='FAULT': print('NEWTRIP',k,rc['guard'],tc)
print('same',same,'lost',lost,'later',late,'earlier',early,'of',len(b))
