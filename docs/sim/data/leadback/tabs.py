import sys, csv
sys.path.insert(0,'C:/wt/leadb3_pa9mco/docs/sim/data/leadback')
import lb_tab as t
R='C:/wt/leadb3_pa9mco/docs/sim/data/leadback/rows3r/'; N='C:/wt/leadb3_scratch/rows/'
def fmt(r):
    c=r['cones'] or '-'
    s={'FINISHED':'finished','FINSHORT':'short','FAULT':'FAULT','UNFINISHED':'UNFIN'}.get(r['state'],r['state'])
    return '%s %s %s h'%(s,c.replace('/',' / '),r['end_h'] or '')
for s in sys.argv[1:]:
    B={r['key']:r for r in t.load(R+s+'_base.csv')}; V={r['key']:r for r in t.load(N+s+'_new.csv')}
    print('###',s)
    for k,b in B.items():
        v=V.get(k)
        if v and (b['state'],b['cones'],b['end_h'])!=(v['state'],v['cones'],v['end_h']):
            print('|',k,'|',fmt(b),'|',fmt(v),'|')
