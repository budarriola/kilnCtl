from settle import *
for var in ('eng','raw','eng_win','raw_win'):
    Z=series(var)
    for now in np.arange(300,t[-1],10):
        if all(abs(mean5(*Z[z],now)-TT)<=1.5 for z in range(3)):
            print(var,'first in band',(ARR+dt.timedelta(seconds=now)).strftime('%H:%M:%S'),[round(mean5(*Z[z],now)-TT,2) for z in range(3)]); break
# which per-zone first
Z=series('eng')
for z in range(3):
    for now in np.arange(300,t[-1],10):
        if abs(mean5(*Z[z],now)-TT)<=1.5:
            print('zone',z,'first within 1.5:',(ARR+dt.timedelta(seconds=now)).strftime('%H:%M:%S')); break
# print 08:10-08:30 per zone 5-min means
for now in range(int((dt.datetime(2026,12,26,8,10)-ARR).total_seconds()),int((dt.datetime(2026,12,26,8,32)-ARR).total_seconds()),120):
    print((ARR+dt.timedelta(seconds=now)).strftime('%H:%M'),[round(mean5(*Z[z],now)-TT,2) for z in range(3)])
