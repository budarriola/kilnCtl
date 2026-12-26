from settle import *
for sl in (2,3,4,5):
    out=[]
    for var,zones,zn in (('eng',[0,1,2],'all3 eng'),('raw',[0,1,2],'all3 raw'),('eng_win',[0,1,2],'top win'),('raw_win',[1,2],'mid+bot')):
        g,ok,info,first,stay=run(var,zones,10,sl)
        out.append('%s %s'%(zn,'never' if first is None else '%d min'%round(first/60)))
    print('slope limit',sl,'C/h:',' | '.join(out))
# per-zone slopes distribution after entry for mid and bot (10 min LS) to see noise
Z=series('eng')
import statistics
for z,nm in ((1,'mid'),(2,'bot'),(0,'top')):
    s=[slope10(*Z[z],now) for now in range(3000,7000,60)]
    print(nm,'10 min slope: median %.1f, p10 %.1f p90 %.1f C/h'%(np.nanmedian(s),np.nanpercentile(s,10),np.nanpercentile(s,90)))
# stored level at each entry
for var,zones,mn in (('eng',[0,1,2],44),('eng_win',[0,1,2],55),('raw',[0,1,2],69),('raw_win',[0,1,2],69),('eng',[0,1,2],43)):
    Z=series(var); now=mn*60
    print(var,mn,'mean level offset all3 %+.2f'%np.mean([mean5(*Z[z],now)-TT for z in range(3)]))
