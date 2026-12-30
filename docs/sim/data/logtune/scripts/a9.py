from prep import *
g=grid(ts(D,2,50),ts(D,4,2))
for i in range(0,len(g),24):
    x=g[i]; j=np.clip(np.searchsorted(t,x,side='right')-1,0,len(t)-1)
    print(dt.datetime.fromtimestamp(x,dt.timezone.utc).strftime('%H:%M'),D['phase'][j],'tgt %.1f'%D['target'][j],'lock',D['lock'][j],'act',' '.join('%.1f'%D[f'z{z}_act'][j] for z in range(3)),'duty',' '.join('%.3f'%D[f'z{z}_duty'][j] for z in range(3)),'on-frac(6min)',' '.join('%.2f'%zs(f'z{z}_on',g)[i:i+36].mean() for z in range(3)))
