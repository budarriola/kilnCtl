import csv,sys
a=list(csv.DictReader(open(sys.argv[1]))); b=list(csv.DictReader(open(sys.argv[2])))
key=lambda r:(r.get('plant'),r.get('scen',''),r.get('inj'),r.get('zone',''),r.get('ct'),r.get('seed',''))
A={key(r):r for r in a}; B={key(r):r for r in b}
n=0;lost=[];later=[];same=0;earlier=0;missing=0
for k,x in A.items():
    y=B.get(k)
    if y is None: missing+=1; continue
    n+=1
    if x['trip_guard'] and not y['trip_guard']: lost.append((k,x['trip_guard'],x['delay_s'],y['fin'],y['flt'])); continue
    if x['trip_guard'] and y['trip_guard']:
        dx=int(float(x['delay_s'] or 0)); dy=int(float(y['delay_s'] or 0))
        tx=float(x['trip_trueC'] or 0); ty=float(y['trip_trueC'] or 0)
        if dy-dx>0 or ty-tx>0.5:
            later.append((k,x['trip_guard'],dx,tx,y['trip_guard'],dy,ty))
        elif dy<dx: earlier+=1
        else: same+=1
print('compared',n,'missing in new',missing,'same',same,'earlier',earlier,'later/hotter',len(later),'lost',len(lost))
for l in lost: print('LOST',l)
for l in later: print('LATER',l, 'BAD' if (l[5]-l[2]>120 or l[6]-l[3]>10) else '')
