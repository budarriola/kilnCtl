import csv,sys
b={(x['plant'],x['start'],x['ct'],x['fault'],x['inj']):x for x in csv.DictReader(open(sys.argv[1]))}
n=0
def sec(t): return int(t.split('@')[1]) if t else None
for x in csv.DictReader(open(sys.argv[2])):
    y=b[(x['plant'],x['start'],x['ct'],x['fault'],x['inj'])]
    tb,tn=sec(y['trip']),sec(x['trip'])
    c=float(x['cone'].split('/')[0]) if x['cone'] else None
    flag=[]
    if (tb is None)!=(tn is None) : flag.append('DETECT-CHANGE')
    elif tb is not None and tn-tb>600: flag.append('LATER %d'%(tn-tb))
    elif tb is not None and tn!=tb: flag.append('d%+d'%(tn-tb))
    if c is not None and c>0.35: flag.append('CONE %.2f'%c)
    if x['trip'].split('@')[0]!=y['trip'].split('@')[0]: flag.append('guard %s->%s'%(y['trip'].split('@')[0],x['trip'].split('@')[0]))
    if flag: print(x['plant'],x['start'],'ct',x['ct'],x['fault'],x['inj'],'base',y['trip'],'new',x['trip'],x['cone'],flag)
