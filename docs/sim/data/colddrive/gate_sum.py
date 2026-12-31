import csv,sys,collections
A={ (r['plant'],r['gains'],r['prof'],r['start'],r['ct']):r for r in csv.DictReader(open(sys.argv[1]))}
B={ (r['plant'],r['gains'],r['prof'],r['start'],r['ct']):r for r in csv.DictReader(open(sys.argv[2]))}
def cone(r):
    try: return [float(v) for v in r['cone'].split('/')]
    except: return None
fault_a=sum(1 for r in A.values() if r['state']=='FAULT'); fault_b=sum(1 for r in B.values() if r['state']=='FAULT')
new_f=[k for k in A if B[k]['state']=='FAULT' and A[k]['state']!='FAULT']
fixed=[k for k in A if A[k]['state']=='FAULT' and B[k]['state']!='FAULT']
late=[];worse=[];newshort=[];outc=[]
for k in A:
    x,y=A[k],B[k]
    if x['state'] in('DONE','SHORT') and y['state'] in('DONE','SHORT'):
        d=(float(y['hours'])-float(x['hours']))*60
        if d>5: late.append((k,round(d)))
        cx,cy=cone(x),cone(y)
        if cx and cy:
            w=max(abs(b)-abs(a) for a,b in zip(cx,cy))
            if w>0.05: worse.append((k,round(w,2)))
        if x['state']=='DONE' and y['state']=='SHORT': newshort.append(k)
    elif x['state'] in('DONE','SHORT') and y['state'] not in('DONE','SHORT'): outc.append((k,y['state']))
print('rows',len(A),'faults base',fault_a,'proto',fault_b,'new faults',new_f,'fixed',len(fixed))
print('finish >5 min later:',late)
print('cone worse >0.05:',worse)
print('new SHORT:',newshort,'other new non-finish:',outc)
