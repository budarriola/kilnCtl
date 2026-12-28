import csv,sys
b={r['key']:r for r in csv.DictReader(open(sys.argv[1]))}; n={r['key']:r for r in csv.DictReader(open(sys.argv[2]))}
def c(r): 
    try: return [float(x) for x in r['cones'].split('/')]
    except: return None
ch=0; worse=[]; over_b=over_n=0; newf=[]
for k,x in b.items():
    y=n.get(k)
    if not y: continue
    cb,cn=c(x),c(y)
    if cb and max(cb)>0.35: over_b+=1
    if cn and max(cn)>0.35: over_n+=1
    if (x['state'],x['cones'],x['end_h'])!=(y['state'],y['cones'],y['end_h']):
        ch+=1
        if y['state']=='FAULT' and x['state']!='FAULT': newf.append(k)
        flag=''
        if cb and cn:
            colder=min(a-b2 for a,b2 in zip(cn,cb))
            if colder<-0.1 and max(cb)<=0.35: flag='COLDER>0.1 (base not over)'
            if max(cn)>0.35 and max(cb)<=0.35: flag='NEWOVER'
        if '-v' in sys.argv or flag or x['state']!=y['state']: print(k,x['state'],x['cones'],x['end_h'],'->',y['state'],y['cones'],y['end_h'],flag)
print('rows',len(b),'changed',ch,'over0.35 base',over_b,'new',over_n,'newfaults',newf)
