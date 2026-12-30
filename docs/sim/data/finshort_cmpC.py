import collections,re,json,sys
K=['end','end_s','inject_s','fault_t','guard','peak_bot','peak_mid','peak_top','cone_b','cone_m','cone_t','hours','fs_zone','releases']
def load(p):
    r={}
    for l in open(p).read().splitlines()[1:]:
        lab,rest=l.split(',',1); f=rest.split(','); r[lab]=dict(zip(K,f))
    return r
d=load('C_dev.csv'); n=load('C_new.csv')
print('rows',len(d),len(n))
conv=[];diff=[]
for k,a in d.items():
    b=n[k]
    same=all(a[c]==b[c] for c in ('end_s','peak_bot','peak_mid','peak_top','cone_b','cone_m','cone_t','hours'))
    if a['end']!=b['end']: conv.append((k,a,b,same))
    elif not same: diff.append(k)
print('end label changes',len(conv),'| other rows differing in end_s/peaks/cones/hours:',diff)
print('dev end labels',collections.Counter(a['end'] for a in d.values()),'new',collections.Counter(a['end'] for a in n.values()))
cls=collections.Counter(); allsame=True
for k,a,b,same in conv:
    s,z,f,p,at=k.split('|')
    cls[f]+=1; allsame&=same
    print(k,a['end'],'->',b['end'],'guard',a['guard'],'fs_zone',b['fs_zone'],'faulted zone',z,'end_s',a['end_s'],'releases',a['releases'],'identical' if same else 'DIFFERS')
print(cls,'all identical',allsame)
