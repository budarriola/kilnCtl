import csv,sys,collections
def load(f): return list(csv.DictReader(open(f)))
def mx(r):
    v=[float(x) for x in r['maxrd'].split('/') if x and float(x)>-1e8]
    return max(v) if v else None
def summ(rows,title):
    print('##',title)
    key=lambda r:(r['plant'],r['gains'],r['prof'],r['scen'])
    g=collections.OrderedDict()
    for r in rows: g.setdefault(key(r),{})[int(r['limit'])]=r
    diff=0
    for k,d in g.items():
        cells=[]
        for lim in (1355,1330,1316,1305):
            r=d.get(lim)
            if not r: cells.append('-');continue
            m=mx(r)
            c=r['cone'].split('/')
            cells.append('%s%s max%s %s'%('F' if r['flt']=='1' else ('ok' if r['fin']=='1' else 'run'), '' ,('%.0f'%m) if m else '?', (r['trip'] or '')[:28]))
        print(k,' | '.join(cells))
if __name__=='__main__':
    summ(load(sys.argv[1]),sys.argv[1])
