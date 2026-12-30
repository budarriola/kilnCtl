import csv,sys,collections,statistics as st
REF={'brtf6slow':[1187,1189,1187],'brtf6nom':[1196,1225,1222],'p15n':[1215,1219,1218],'p15s':[1215,1216,1208]}
def load(p):
    r={}
    for x in list(csv.reader(open(p)))[1:]:
        r[x[0]]=dict(end=x[1],end_s=int(x[2]) if x[2] else 0,g=x[5],pk=[float(v) for v in x[6:9]],cone=[float(v) for v in x[9:12]],follow=x[15] if len(x)>15 else '')
    return r
d=load(sys.argv[1]); n=load(sys.argv[2])
chg=[k for k in d if (d[k]['end'],d[k]['end_s'],d[k]['pk'])!=(n[k]['end'],n[k]['end_s'],n[k]['pk'])]
print('class | rows | faulty-zone true peak above plan peak, C: dev median / max, new median / max | rows new >+30 C (dev) | faulty-zone cone dev median / new median | end later by median s')
by=collections.defaultdict(list)
for k in chg: by[k.split('|')[2]].append(k)
for c,ks in sorted(by.items()):
    fz=lambda k:int(k.split('|')[1][1])
    od=[d[k]['pk'][fz(k)]-REF[k.split('|')[0]][fz(k)] for k in ks]; on=[n[k]['pk'][fz(k)]-REF[k.split('|')[0]][fz(k)] for k in ks]
    cd=[d[k]['cone'][fz(k)] for k in ks]; cn=[n[k]['cone'][fz(k)] for k in ks]
    print('%s | %d | %+.0f / %+.0f , %+.0f / %+.0f | %d (%d) | %+.2f / %+.2f | %d'%(c,len(ks),st.median(od),max(od),st.median(on),max(on),sum(v>30 for v in on),sum(v>30 for v in od),st.median(cd),st.median(cn),st.median(n[k]['end_s']-d[k]['end_s'] for k in ks)))
if len(sys.argv)>3:
    for k in by.get(sys.argv[3],[]): print(k,d[k]['end'],d[k]['end_s'],d[k]['g'],'->',n[k]['end'],n[k]['end_s'],n[k]['g'],n[k]['follow'],n[k]['cone'])
