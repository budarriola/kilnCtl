import sys, json, re
from atlib import *
def rec(exe, name, bracket, ttest, extra=None, onez=False):
    ex = {'KILN_ATOK_BAND':'3'}
    if extra: ex.update(extra)
    if onez: ex['KILN_ONEZONE']='1'
    if ttest: ex['KILN_TUBE_TTEST']=str(ttest)
    o = run(exe, bracket, 'default', 'v0', extra=ex); p = parse(o)
    d = dict(name=name, bracket=bracket, stated=ttest, onez=onez, state=p.get('state'), hours=p.get('hours'), ttest=p.get('ttest'), dwell_s=p.get('dwell_s'), flags=p.get('flags'), reason=(p.get('reason') or '')[:60], kinds=''.join(x[2] for x in p.get('zones',[])))
    m = re.search(r'HOLD@(\d+)s CLIMB@(\d+)s SETTLE@(\d+)s DWELL@(\d+)s', o)
    if m: d.update(hold=int(m.group(1)), climb=int(m.group(2)), settle=int(m.group(3)), dwell=int(m.group(4)))
    m = re.search(r'relay ticks (\d+)', o); d['relay']=int(m.group(1)) if m else None
    m = re.search(r'K_i err ([\w.+-]+) w_i err ([\w.+-]+)', o); d['kerr']=m.groups() if m else None
    m = re.search(r'u_cp = ([\d. ]+) at (\d+) s', o); d['ucp']=m.group(1).strip() if m else None
    rows = tl_rows(o)
    if m and rows:
        cp = int(m.group(2)); r = min(rows, key=lambda r: abs(r[0]-cp)); d['tcp'] = round(sum(r[3])/3,0)
    d['gains'] = p.get('gains')
    d['zones'] = p.get('zones')
    d['out'] = o
    return d
if __name__=='__main__':
    exe = sys.argv[1]; tag = sys.argv[2]
    extra = json.loads(sys.argv[3]) if len(sys.argv)>3 else None
    jobs=[]
    for onez,brs in ((False,['nom','low','high','asrun']),(True,['nom','low','high'])):
        for br in brs:
            for st in (1222.2,1285.0):
                jobs.append((br,st,onez))
    res = pmap(lambda j: rec(exe, '%s_%s_%s_%d'%(tag,'1z' if j[2] else '3z', j[0], j[1]), j[0], j[1], extra, j[2]), jobs, 8)
    out=[]
    for d in res:
        o=d.pop('out'); open('out_%s.txt'%d['name'],'w').write(o); out.append(d)
        print(d['name'], d['state'], d['hours'], 'T',d['ttest'],'cp',d.get('tcp'),'@',d.get('hold'),'dwell@',d.get('dwell'),'dwell_s',d['dwell_s'],'relay',d['relay'],'kerr',d['kerr'],d['kinds'],d['reason'][:40])
    json.dump(out, open('res_%s.json'%tag,'w'), default=str)
