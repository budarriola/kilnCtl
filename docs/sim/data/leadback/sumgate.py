import sys, csv, glob, os, collections
sys.path.insert(0,'C:/wt/leadb3_pa9mco/docs/sim/data/leadback')
import lb_tab as t
R='C:/wt/leadb3_pa9mco/docs/sim/data/leadback/rows3r/'; N='C:/wt/leadb3_scratch/rows/'
def zs(r):
    c=t.cones(r)
    if not c or r['state'] not in ('FINISHED','FINSHORT'): return None
    sl=int(r.get('zone') or 2) if float(r.get('slip') or 0)>0 else -1
    return [v for i,v in enumerate(c) if i!=sl]
def cmp(b,v,name,misread=False):
    B={r['key']:r for r in t.load(b)}; V={r['key']:r for r in t.load(v)}
    c=collections.Counter(); lines=[]
    for k,bb in B.items():
        vv=V.get(k)
        if vv is None: c['missing']+=1; continue
        c['rows']+=1
        if (bb['state'],bb['cones'],bb['end_h'],bb['detail'])==(vv['state'],vv['cones'],vv['end_h'],vv['detail']): c['same']+=1; continue
        c['changed']+=1
        zb,zv=zs(bb),zs(vv)
        if vv['state']=='FAULT' and bb['state']!='FAULT': c['newfault']+=1; lines.append('NEWFAULT '+k+' '+bb['state']+' -> '+vv['state']+' '+vv['detail'])
        if bb['state']=='FAULT' and vv['state']!='FAULT': c['faultcured']+=1
        if vv['state']=='UNFINISHED' and bb['state']!='UNFINISHED': c['newunfin']+=1; lines.append('NEWUNFIN '+k)
        if zv and max(zv)>0.35 and not (zb and max(zb)>0.35): c['newover']+=1; lines.append('NEWOVER %s %s %s -> %s %s'%(k,bb['state'],bb['cones'],vv['state'],vv['cones']))
        if zb and zv and max(abs(x) for x in zb)<=0.35 and max(abs(x) for x in zv)-max(abs(x) for x in zb)>0.1: c['worse']+=1; lines.append('WORSE %s %s -> %s'%(k,bb['cones'],vv['cones']))
        if zv and (not zb or max(abs(x) for x in zb)>0.35) and max(abs(x) for x in zv)<=0.35: c['cured']+=1
    c['unfinished_new']=sum(1 for r in V.values() if r['state']=='UNFINISHED'); c['unfinished_base']=sum(1 for r in B.values() if r['state']=='UNFINISHED')
    print(name, dict(c))
    for l in lines: print('   ',l)
if __name__=='__main__':
    for s in sys.argv[1:]:
        for tag,base in (('dev',R+s+'_base.csv'),('tip',R+s+'_new.csv')):
            if os.path.exists(N+s+'_new.csv') and os.path.exists(base): cmp(base,N+s+'_new.csv','%s vs %s'%(s,tag))
