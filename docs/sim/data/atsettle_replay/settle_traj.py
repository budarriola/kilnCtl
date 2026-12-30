from settle import *
print('trajectory eng_win (top window-avg), 5-min mean offset C / 10-min slope C/h; every 10 min')
Z=series('eng_win'); Zr=series('raw_win')
for now in range(1200,9000,600):
    row=[]
    for z in range(3):
        row.append('%+5.1f/%+5.1f'%(mean5(*Z[z],now)-TT,slope10(*Z[z],now)))
    rr='%+5.1f/%+5.1f'%(mean5(*Zr[0],now)-TT,slope10(*Zr[0],now))
    print('%3d min'%(now/60),' | '.join(row),'| top raw win %s'%rr)
print()
for off,sl in ((10,3),(10,5),(10,8),(6,3),(5,5),(3,3)):
    for var,zones,zn in (('eng',[0,1,2],'top eng'),('raw_win',[0,1,2],'top raw win'),('raw_win',[1,2],'mid+bot')):
        g,ok,info,first,stay=run(var,zones,off,sl)
        print(off,sl,zn,'first',None if first is None else round(first/60), 'frac ok after first %.2f'%(ok[ok.argmax():].mean() if ok.any() else 0))
