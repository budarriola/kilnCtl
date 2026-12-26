import csv,sys
from collections import Counter
for fn in sys.argv[1:]:
    rs=list(csv.DictReader(open(fn)))
    c=Counter(); 
    for r in rs:
        if r['trip_guard']=='guard 3': c[r['plant']+'|'+r['prof']]+=1
    g3=sum(c.values()); other=Counter(r['trip_guard'] for r in rs if r['trip_guard'] and r['trip_guard']!='guard 3')
    print(fn,'rows',len(rs),'guard3 false',g3,'other trips',dict(other))
    if g3: print('   by plant:',dict(Counter(k.split('|')[0] for k in c.elements())))
