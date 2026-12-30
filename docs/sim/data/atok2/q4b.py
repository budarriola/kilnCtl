import sys
from atlib import *
exe=sys.argv[1]
cfgs={"base":{}, "ti3000":{"KILN_ATOK_TI":"3000"},"ti1800":{"KILN_ATOK_TI":"1800"},"ti1200":{"KILN_ATOK_TI":"1200"},"ti900":{"KILN_ATOK_TI":"900"}}
for c,x in cfgs.items():
    o=run(exe,'nom','default','v0',x); p=parse(o); s=settle_summary(o)
    rows=[r for r in tl_rows(o) if r[1]==3]
    pk=max(max(r[3]) for r in tl_rows(o))
    print(c,p.get('state'),p.get('hours'),(p.get('reason') or '')[:70],'peak rd %.1f'%pk,'settle',s and s['len_h'], s and (s['bot'],s['mid'],s['top']))
