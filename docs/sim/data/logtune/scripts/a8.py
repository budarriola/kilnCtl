from prep import *
g=grid(ts(D,21,44,25),ts(D,8,24,26))
tg=zs('target',g); ph=np.array([D['phase'][np.clip(np.searchsorted(t,x,side='right')-1,0,len(t)-1)] for x in g])
print('hourly: UTC | target | phase | on-frac z0 z1 z2 | readings')
for b in range(0,len(g),180):
    s=slice(b,b+180)
    print(dt.datetime.fromtimestamp(g[b],dt.timezone.utc).strftime('%d %H:%M'),'tgt %.0f'%np.nanmean(tg[s]),ph[b],' '.join('%.3f'%zs(f'z{z}_on',g)[s].mean() for z in range(3)),'|',' '.join('%.1f'%np.nanmean(zs(f'z{z}_act',g)[s]) for z in range(3)), 'seg',int(zs('seg',g)[b]))
