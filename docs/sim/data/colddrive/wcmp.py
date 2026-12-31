import csv,sys
def load(f): return {(r['plant'],r['gains'],r['extra']):r for r in csv.DictReader(open(f))}
A=load(sys.argv[1]); B=load(sys.argv[2])
same=later=earlier=lost=gained=0; ex=[]
fa=sum(1 for r in A.values() if r['state']=='FAULT'); fb=sum(1 for r in B.values() if r['state']=='FAULT')
for k,x in A.items():
    y=B[k]
    if x['state']=='FAULT' and y['state']=='FAULT':
        d=int(y['trip_s'])-int(x['trip_s'])
        if d>60: later+=1; ex.append((k,x['guard'],x['trip_s'],y['guard'],y['trip_s'],d))
        elif d<-60: earlier+=1
        else: same+=1
    elif x['state']=='FAULT' and y['state']!='FAULT': lost+=1; ex.append((k,x['guard'],x['trip_s'],y['state'],y['hours']))
    elif x['state']!='FAULT' and y['state']=='FAULT': gained+=1
    else: same+=1
print(sys.argv[2],'rows',len(A),'faults base',fa,'proto',fb,'same(+-60 s)',same,'later>60s',later,'earlier',earlier,'found by base only',lost,'found by proto only',gained)
for e in ex[:40]: print(' ',*e)
