import csv, sys, collections
a=list(csv.DictReader(open(sys.argv[1]))); b=list(csv.DictReader(open(sys.argv[2])))
print('plant inj ct | base: guard@delay s / trueC | new')
for x,y in zip(a,b):
    def f(r): return ('%s %s s %s C'%(r['trip_guard'] or ('fin' if r['fin']=='1' else 'none'),r['delay_s'],r['trip_trueC'])) if r['trip_guard'] else ('no trip fin%s flt%s end %s'%(r['fin'],r['flt'],r['end_s']))
    fx,fy=f(x),f(y)
    print(x['plant'],x['inj'],'ct'+x['ct'],'s%s'%x['seed'],'|',fx,'|',fy, '' if fx==fy else '  <<DIFF')
