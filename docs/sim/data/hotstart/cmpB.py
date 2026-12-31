import csv,sys,collections
def key(r): return (r['plant'],r['start'],r['extra'].split(' ')[0].split('|')[0])
def tagk(r): return (r['plant'],r['start'],r['extra'])
base={tagk(r):r for r in csv.DictReader(open('r_B_base.csv'))}
def cls(r):
    if r['flt']=='0' and r['fin']=='1': return 'ok'
    return (r['trip_guard'] or 'other')
for f in sys.argv[1:]:
    c=collections.Counter(); worse=[]
    for r in csv.DictReader(open(f)):
        b=base[tagk(r)]
        c[(cls(b)=='ok', cls(r)=='ok')]+=1
        if cls(b)=='ok' and cls(r)!='ok': worse.append((r['plant'],r['start'],r['extra'][4:]))
    ng3=sum(1 for r in csv.DictReader(open(f)) if r['trip_guard']=='guard 3')
    print(f,'(base ok,now ok):',dict(c),'guard3 trips',ng3,'worse',worse)
