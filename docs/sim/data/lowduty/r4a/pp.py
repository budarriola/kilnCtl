import sys,re
def parse(fn):
    rows=[];last=None
    for l in open(fn,errors='replace'):
        if l.startswith('HACC_RUN'): last=int(l.split()[1])
        elif l.startswith('HACC_FIRE'):
            m=re.match(r'HACC_FIRE tag (\S*)\s+who (M1|ORACLE|)\s*seed (\d+) hold_s (\d+) cone (\d) (.*)',l)
            tag,who,seed,hold,cone,rest=m.groups()
            d=dict(run=last,tag=tag,who=who,seed=int(seed),hold=int(hold),cone=int(cone))
            t=rest.split()
            for k in range(0,len(t),2): d[t[k]]=float(t[k+1])
            rows.append(d)
    return rows
def pairs(rows):
    return [(r,rows[i+1]) for i,r in enumerate(rows) if r['who']=='M1' and i+1<len(rows) and rows[i+1]['who']=='ORACLE']
if __name__=='__main__':
    pr=sys.argv[1]
    c=pairs(parse(f'tr/{pr}_c.txt'));n=pairs(parse(f'tr/{pr}_n.txt'))
    print(pr)
    for (m,o),(m2,o2) in zip(c,n):
        f=lambda a,b,k:'%s %.2f/%.2f'%(k,a[k],b[k])
        print(' %-8s s%d runs %d/%d | over M1 %.3f->%.3f ORC %.3f->%.3f exc %.3f->%.3f | under M1 %.3f->%.3f ORC %.3f->%.3f | mean_lo M1 %.3f->%.3f ORC %.3f->%.3f | settle M1 %.0f->%.0f ORC %.0f->%.0f | p2p M1 %.2f->%.2f ORC %.2f->%.2f'%(
          m['tag'] or '-',m['seed'],m['run'],o['run'],
          m2['over'],m['over'],o2['over'],o['over'],m2['over']-o2['over'],m['over']-o['over'],
          m2['under'],m['under'],o2['under'],o['under'],m2['mean_lo'],m['mean_lo'],o2['mean_lo'],o['mean_lo'],
          m2['settle'],m['settle'],o2['settle'],o['settle'],m2['p2p'],m['p2p'],o2['p2p'],o['p2p']))
