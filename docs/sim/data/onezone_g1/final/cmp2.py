import csv,sys,collections
b={r['key']:r for r in csv.DictReader(open(sys.argv[1]))}; n={r['key']:r for r in csv.DictReader(open(sys.argv[2]))}
FAULTSET='--fault' in sys.argv
def f(x):
    try:return float(x)
    except:return None
lab=collections.Counter(); colder=[]; newf=[]; hotter=[]; later=[]; earlier=[]
for k in sorted(set(b)&set(n)):
    x,y=b[k],n[k]; lab[(x['state'],y['state'])]+=1
    xc,yc=f(x['cone_err']),f(y['cone_err']); xe,ye=f(x['end_s']),f(y['end_s'])
    if y['state']=='FAULT' and x['state']!='FAULT': newf.append((k,x['state'],y['state']))
    if xc is not None and yc is not None:
        if yc<xc-0.1: colder.append((k,x['state'],y['state'],xc,yc,xe,ye))
        if yc>xc+0.1: hotter.append((k,xc,yc))
    if xe is not None and ye is not None:
        if ye>xe+0.5: later.append((k,x['state'],y['state'],xe,ye,x.get('trueC'),y.get('trueC')))
        if ye<xe-0.5: earlier.append((k,x['state'],y['state'],xe,ye,x.get('trueC'),y.get('trueC')))
print('rows',len(set(b)&set(n)),'only in one',len(set(b)^set(n)))
for (a,c),v in sorted(lab.items()):
    if a!=c: print('  ',a,'->',c,v)
print('same label',sum(v for (a,c),v in lab.items() if a==c))
print('new FAULT',len(newf)); [print('  ',t) for t in newf]
print('colder than base by >0.1 cone',len(colder)); [print('  ',t) for t in colder]
print('hotter',len(hotter)); 
print('heat cut later',len(later),'earlier',len(earlier))
if '--list' in sys.argv:
    [print('  later',t) for t in later]; [print('  earlier',t) for t in earlier]; [print('  hotter',t) for t in hotter]
