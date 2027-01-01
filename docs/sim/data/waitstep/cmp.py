import csv,sys
a={r['tag']:r for r in csv.DictReader(open(sys.argv[1]))}
b={r['tag']:r for r in csv.DictReader(open(sys.argv[2]))}
def cone(r):
    try: return max(abs(float(x)) for x in r['cone_err'].split('/'))
    except: return None
chg=0; newf=[]; fixed=[]; worse=[]; unfin=[]
for t,x in a.items():
    y=b.get(t)
    if not y: continue
    same = all(x[k]==y[k] for k in ('state','trip_s','end_s','cone_err'))
    if same: continue
    chg+=1
    fa=x['state'].startswith('FAULT'); fb=y['state'].startswith('FAULT')
    if fb and not fa: newf.append((t,y['guard'],y['trip_s']))
    if fa and not fb: fixed.append((t,y['state'],y['cone_err']))
    ca,cb=cone(x),cone(y)
    if cb is not None and ca is not None and cb>0.35 and ca<=0.35: worse.append((t,x['cone_err'],y['cone_err']))
    if y['state'] in ('RUNNING','ERR','REFUSED') : unfin.append((t,y['state']))
print('rows',len(a),'compared',len(b),'changed',chg)
print('base faults',sum(r['state'].startswith('FAULT') for r in a.values()),'fix faults',sum(r['state'].startswith('FAULT') for r in b.values()))
print('NEW FAULTS',newf); print('FIXED',len(fixed)); [print(' ',f) for f in fixed]; print('WORSE>0.35',worse); print('UNFINISHED',unfin)
