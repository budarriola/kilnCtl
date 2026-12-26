from prep import *
g=grid(ts(D,8,24),ts(D,12,28,26))
print('30-min block means of on-frac (UTC start)  top mid bot | ct-based | top reading raw, mid, bot')
for b in range(0,len(g),180):
    s=slice(b,b+180)
    r=[]
    for z in range(3): r.append(zs(f'z{z}_on',g)[s].mean())
    c=[ (zs(f'z{z}_ct',g)[s].mean()) for z in range(3)]
    a=[ np.nanmean(zs(f'z{z}_act',g)[s]-zs(f'z{z}_corr',g)[s]) for z in range(3)]
    cm=[ np.nanmean(zs(f'z{z}_duty',g)[s]) for z in range(3)]
    print(dt.datetime.fromtimestamp(g[b],dt.timezone.utc).strftime('%H:%M'),' '.join('%.3f'%x for x in r),'| cmd',' '.join('%.3f'%x for x in cm),'| ct',' '.join('%.1f'%x for x in c),'| raw',' '.join('%.1f'%x for x in a),'| ch2 %.1f safety %.1f'%(np.nanmean(zs('ch2',g)[s]),np.nanmean(zs('safety',g)[s])))
