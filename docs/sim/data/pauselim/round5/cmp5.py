import csv,sys,collections
def load(f):
    d=collections.defaultdict(dict)
    for r in csv.DictReader(open(f)): d[r['key']][r['exe']]=r
    return d
def cone(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except: return None
def judge(f,show=True):
    d=load(f); nfb=nff=0; bad=[]
    for k,v in d.items():
        b=v.get('base');n=v.get('fin')
        if not b or not n: continue
        fb=b['state']=='FAULT'; fn=n['state']=='FAULT'; nfb+=fb; nff+=fn
        cb,cn=cone(b),cone(n); flag=[]
        if fn: flag.append('FAULT')
        if cn and max(cn)>0.35 and not (cb and max(cb)>0.35): flag.append('OVER>0.35')
        if cn and cb and not fb and min(cn)<min(cb)-0.35: flag.append('LOWER')
        if flag: bad.append((k,flag,b,n))
        if show: print('%-62s base %-9s %-18s %7s %-22s | fin %-9s %-18s %7s %s %s'%(k.split('|',1)[1][:62],b['state'],b['detail'][:18],b['end_h'],b['cones'],n['state'],n['detail'][:18],n['end_h'],n['cones'],flag))
    print('rows',len(d),'faults base',nfb,'fin',nff,'flagged',len(bad))
    return bad
if __name__=='__main__':
    for f in sys.argv[1:]: print('==',f); judge(f)
