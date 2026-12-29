import sys,os; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, evaladj as EA, numpy as np
OUT=EA.OUT
def get(prefix,c,pl,arm):
    p=os.path.join(OUT,f'{prefix}_{c}_{pl}_{arm}')
    if not os.path.exists(p+'.done'): return None
    fs=aw.load_fires(p+'.txt')
    return EA.stats(fs) if fs else None
def row(prefix,c,pl,arms=(0,1,2)):
    s=[get(prefix,c,pl,a) for a in arms]
    if s[0] is None: return None
    return s
def fmt(s):
    if s is None: return '-'
    return '%.2f / %+.2f / %+.2f / %d+%d / %.1f'%(s['late_mean'],s['over'],s['under'],s['faults'],s['unfin'],s['hours'])
lines=[]
def P(x=''): lines.append(x); print(x)
P('| case | plant | OFF: late mean abs err / worst over / worst under / faults+unfinished / mean hours | ON (estimator) | verdict ON vs OFF | ORACLE (true power) | verdict ORACLE vs OFF |')
P('|---|---|---|---|---|---|---|')
for c in EA.CASES:
    for pl in EA.PL:
        s=row('ADJ',c,pl)
        if s is None: continue
        v1=EA.verdict(s[0],s[1]) if s[1] else 'n/a'; v2=EA.verdict(s[0],s[2]) if s[2] else '-'
        P('| %s | %s | %s | %s | %s | %s | %s |'%(c,pl,fmt(s[0]),fmt(s[1]),v1,fmt(s[2]),v2))
P()
P('| break-it | plant | OFF | ON | verdict | applied scales ON (end) |')
P('|---|---|---|---|---|---|')
for c in ['tcbias','leak10','tcdrop']:
    for pl in ['small','ok2','oz44']:
        s=row('BRK',c,pl,arms=(0,1))
        if s is None or s[1] is None: continue
        P('| %s | %s | %s | %s | %s | %s |'%(c,pl,fmt(s[0]),fmt(s[1]),EA.verdict(s[0],s[1]),[round(x,2) for x in s[1]['applied']]))
open(r'C:\wt\agewatch_s\adj_tables.md','w').write('\n'.join(lines))
