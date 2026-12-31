import csv,sys
def sec(t): return int(t.split('@')[1]) if t else None
b={(x['plant'],x['start'],x['ct'],x['fault'],x['inj']):x for x in csv.DictReader(open('f_base.csv'))}
nd=late=cone=rows=0; maxc=-9
for x in csv.DictReader(open(sys.argv[1])):
    y=b[(x['plant'],x['start'],x['ct'],x['fault'],x['inj'])]; rows+=1
    tb,tn=sec(y['trip']),sec(x['trip'])
    inj=int(x['inj'][1:]) if x['inj'].startswith('t') else 0
    if (tb is None)!=(tn is None): nd+=1; print('DETECT',x['plant'],x['start'],x['ct'],x['fault'],x['inj'],y['trip'],'->',x['trip'],x['cone'])
    elif tb is not None and tn-tb>600: late+=1; print('LATE',x['plant'],x['start'],x['ct'],x['fault'],x['inj'],y['trip'],'->',x['trip'])
    try:
        c=float(x['cone'].split('/')[0]); maxc=max(maxc,c)
        if c>0.35: cone+=1
    except: pass
print(sys.argv[1],'rows',rows,'detection changes',nd,'later >600 s',late,'cone>0.35',cone,'max',maxc)
