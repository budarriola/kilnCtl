import csv,sys,collections
def L(f): return [r for r in csv.DictReader(open(f))]
b=L(sys.argv[1]); t=L(sys.argv[2]); mode=sys.argv[3] if len(sys.argv)>3 else 'h'
key=lambda r:(r['plant'],r['cone'],r['pct'],r['start'],r['ct'],r['noise'],r['extra'].replace(';NOL2=1',''))
tm={key(r):r for r in t}
def g3(r): return r['state']=='FAULT' and r['guard']=='guard 3'
c=collections.Counter(); out=[]
for rb in b:
    rt=tm[key(rb)]
    tb=rb['trip_s'] if rb['state']=='FAULT' else None; tt=rt['trip_s'] if rt['state']=='FAULT' else None
    ident=(rb['state'],rb['guard'],rb['trip_s'],rb['end_h'],rb['cones'])==(rt['state'],rt['guard'],rt['trip_s'],rt['end_h'],rt['cones'])
    if mode=='h':
        c['dev g3']+=g3(rb); c['tip g3']+=g3(rt)
        c['dev g3 margin']+= g3(rb) and 'rose' in rb['msg']; c['tip g3 margin']+=g3(rt) and 'rose' in rt['msg']
        c['dev other fault']+= rb['state']=='FAULT' and not g3(rb); c['tip other fault']+= rt['state']=='FAULT' and not g3(rt)
        if g3(rt) and not g3(rb): c['NEW g3 on tip']+=1; out.append(('NEW',key(rb),rt['trip_s']))
        c['identical']+=ident
        if rt['state']=='FAULT' and not g3(rt) and rb['state']!='FAULT': out.append(('NEWFAULT',key(rb),rt['guard'],rt['trip_s']))
    else:
        if ident: c['identical']+=1; continue
        if rb['state']=='FAULT' and rt['state']!='FAULT': c['dev finds, tip not']+=1; out.append(('LOST',key(rb)[:2],key(rb)[-1][:60],rb['guard'],tb,rt['state'],rt['end_h']))
        elif rb['state']!='FAULT' and rt['state']=='FAULT': c['tip finds, dev not']+=1; out.append(('GAIN',key(rb)[:2],key(rb)[-1][:60],rt['guard'],tt))
        elif rb['state']=='FAULT' and rt['state']=='FAULT':
            d=int(tt)-int(tb); c['later' if d>0 else 'earlier']+=1; out.append(('DIFF',key(rb)[:2],key(rb)[-1][:60],rb['guard'],tb,rt['guard'],tt,d))
        else: c['other diff']+=1; out.append(('OTH',key(rb)[:2],key(rb)[-1][:60],rb['state'],rb['end_h'],rt['state'],rt['end_h']))
print(dict(c)); 
for o in out: print(*o)
