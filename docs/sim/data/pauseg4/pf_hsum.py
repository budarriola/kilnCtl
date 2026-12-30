import csv,sys
rows=list(csv.DictReader(open(sys.argv[1])))
def mx(c):
    try: v=[float(x) for x in c.split('/') if x not in ('-inf','+inf')]; return max(v) if v else None
    except: return None
base={(r['plant'],r['prof']):r for r in rows if r['level']=='none'}
bad=[];n=0;fall=0;nopause_reached=0
for r in rows:
    if r['level']=='none': continue
    n+=1
    b=base[(r['plant'],r['prof'])]
    cm,cb=mx(r['cone']),mx(b['cone'])
    note=[]
    if r['flt']=='1': note.append('FAULT '+r['trip_guard'])
    if r['fin']!='1' and r['flt']!='1': note.append('NOT FINISHED end %s'%r['end_s'])
    if r['pause_t']=='' : note.append('PAUSE NEVER REACHED')
    if 'Pico' in r['trip_guard']: note.append('PICO')
    if cm is not None and cb is not None and cm-cb>0.35: note.append('cone %+.2f vs none'%(cm-cb))
    if r['fall30']: fall=max(fall,float(r['fall30']))
    if note: bad.append((r['plant'],r['prof'],r['level'],r['pause_s'],'; '.join(note),r['cone']))
print('rows',n,'exceptions',len(bad),'max fall30',fall)
for b in bad: print(b)
for k,b in base.items(): print('base',k,b['fin'],b['flt'],b['cone'],b['hours'],b['trip_guard'])
