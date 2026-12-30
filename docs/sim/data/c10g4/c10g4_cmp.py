import csv,sys
a={r['key']:r for r in csv.DictReader(open(sys.argv[1]))}; b={r['key']:r for r in csv.DictReader(open(sys.argv[2]))}
n=0
for k in a:
    x,y=a[k],b.get(k)
    if y is None: continue
    sx=(x['state'],x['detail'][:22],x['zone'],x['end_h'],x['trip_h']); sy=(y['state'],y['detail'][:22],y['zone'],y['end_h'],y['trip_h'])
    if sx!=sy: n+=1; print(k,'|',x['state'],x['detail'][:26],x['end_h'],x['cones'],'->',y['state'],y['detail'][:26],y['end_h'],y['cones'])
print('rows',len(a),'changed',n)
