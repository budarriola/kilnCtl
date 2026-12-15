import collections,sys
def pct(v,p):
    v=sorted(v); return v[int(round(p*(len(v)-1)))] if v else float('nan')
for ra in (0,1):
  for m in (1,2):
    print('RA',ra,'kill mode',m,'(1: 30 min into dwell, 2: at hold-now)')
    for c in sys.argv[1:]:
        rows=[]
        for l in open(f'out/dead_{c}_ra{ra}_m{m}.txt'):
            if not l.startswith('DEAD'): continue
            f=l.strip().split(','); d=dict(x.split('=') for x in f[5:]); d['preset']=f[1]; rows.append(d)
        ok=[d for d in rows if d['killed']=='1' and d['pre_trip']=='0']
        det=[d for d in ok if d['tripped']=='1']
        g1=[d for d in det if d['reason']=='1']; g2=[d for d in det if d['reason']=='2']
        dt=[float(d['dt_s'])/60 for d in det]
        miss=[d['preset'] for d in ok if d['tripped']!='1']
        print(f"  {c:3s} runs={len(rows)} killed_no_pretrip={len(ok)} detected={len(det)} (g1 {len(g1)}, g2 {len(g2)}, other {len(det)-len(g1)-len(g2)}) min to trip med/p90/max={pct(dt,.5):.1f}/{pct(dt,.9):.1f}/{max(dt) if dt else float('nan'):.1f} missed={len(miss)} {sorted(set(miss))[:6]}")
