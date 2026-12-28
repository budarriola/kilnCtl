import csv,collections
R='C:/wt/tcgap_w2o3yf/docs/sim/data/tcgap/rows/review_flicker.csv'
old=collections.defaultdict(dict)
for r in csv.DictReader(open(R)): old[r['key']][r['exe']]=r
new={r['key']:r for r in csv.DictReader(open('gate_flick.csv'))}
print(len(new), 'new fixed rows;', sum(1 for k in new if k in old),'with old rows')
dead=[r for r in new.values() if r['dead']=='1']
ended=[r for r in dead if r['state'] in('FAULT','FINSHORT')]
print('dead rows',len(dead),'ended by a guard',len(ended))
print([ (r['key'],r['state']) for r in dead if r['state'] not in ('FAULT','FINSHORT')][:10])
mx=0;w=None
for r in ended:
    if r['trip_dt']:
        t=int(r['trip_dt'])
        if t>mx: mx=t; w=r['key']
print('longest trip_dt',mx,w)
healthy=[r for r in new.values() if r['dead']=='0' and r['kind']=='flick' and r['when']!='none']
print('healthy flick rows',len(healthy),collections.Counter(r['state'] for r in healthy))
hot=[(r['key'],r['peak']) for r in new.values() if r['peak'] and float(r['peak'].split('/')[0])>1255]
print('over 1255:',hot)
diff=[]
for k,r in new.items():
    o=old.get(k,{}).get('fixed')
    if o and (o['state'],o['trip'],o['trip_dt'])!=(r['state'],r['trip'],r['trip_dt']): diff.append((k,o['state'],o['trip'][:10],o['trip_dt'],r['state'],r['trip'][:10],r['trip_dt']))
print('differ from the earlier fixed build:',len(diff))
for d in diff[:30]: print(d)
