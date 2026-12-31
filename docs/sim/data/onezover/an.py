import csv,sys
rows=list(csv.DictReader(open(sys.argv[1])))
def key(r): return (r['plant'],r['cone'],r['hold'],r['pwr'],r['noise'],r['fault'])
def rule(r):
    if r['flt']=='1' or r['trip']: return 'FAULT '+r['trip']
    if r['finshort']: return 'finshort:'+r['finshort'][:30]
    if r['wzreason'] not in ('','0'): return 'wzr'+r['wzreason']
    if r['hhend'] not in ('','0'): return 'hh'+r['hhend']
    return 'time'
over=under=0
for r in rows:
    if r['cone_true']=='': print('NO RESULT',key(r),r['refused']); continue
    c=float(r['cone_true'])
    if c>0.35: over+=1
    if c<-0.35: under+=1
    if abs(c)>0.35 or len(sys.argv)>2: print(r['plant'],r['cone'],r['hold'],r['pwr'],r['noise'],'|',r['cone_true'],r['end_h'],r['fin'],r['flt'],'|',rule(r),'arr',r['arrwait'],'st',r['stretch_h'],'peak',r['peak'])
print('over',over,'under',under,'of',len(rows))
