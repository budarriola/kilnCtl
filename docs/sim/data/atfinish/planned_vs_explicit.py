import sys,re
sys.path.insert(0,'.')
from atlib import *
exe='b1'
jobs=[('planned','cone6',{'KILN_ATOK_BAND':'3'}),('explicit981','default',{'KILN_ATOK_BAND':'3','KILN_TUBE_TTEST':'981'})]
for name,lvl,ex in jobs:
    o=run(exe,'nom',lvl,'v0',extra=ex); p=parse(o)
    print(name,p.get('state'),p.get('hours'),p.get('ttest'),p.get('dwell_s'),p.get('flags'),p.get('reason'),'\n ',p.get('phases'))
    open(name+'_b3.out','w').write(o)
    for l in o.splitlines():
        if re.search(r'dwell|second chance|planned|level',l,re.I) and 'TL t=' not in l: print('   ',l[:200])
