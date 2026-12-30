import sys, csv, statistics as st
# usage: g3noise_reallog_stats.py <readings.csv of a real kiln log>  (read only; residual of each temperature column after a 5 min centred median, last 6 h)
p=sys.argv[1]; mode='tail6h'
rows=list(csv.DictReader(open(p, newline='')))
print('rows',len(rows))
from collections import Counter
print(Counter(r['run_state'] for r in rows).most_common())
sel=rows[-2000:] if mode=='tail6h' else rows[-400:-0]
t=[float(r['elapsed_s']) for r in rows]
# 6 h = 21600 s of rows
end=t[-1]
cols=['z0_temp_c','z1_temp_c','z2_temp_c','safety_tc_c','enclosure_c','ch0_temp_c','ch1_temp_c','ch2_temp_c']
def pct(a,q):
    a=sorted(a); k=(len(a)-1)*q; f=int(k); c=min(f+1,len(a)-1); return a[f]+(a[c]-a[f])*(k-f)
def analyse(sel,label):
    print(label,'rows',len(sel),'span_s',float(sel[-1]['elapsed_s'])-float(sel[0]['elapsed_s']),'states',Counter(r['run_state'] for r in sel).most_common(),'max duty',max(float(r[c] or 0) for r in sel for c in ('z0_duty','z1_duty','z2_duty')))
    ts=[float(r['elapsed_s']) for r in sel]
    for c in cols:
        v=[(ts[i],float(r[c])) for i,r in enumerate(sel) if r[c]!='']
        if len(v)<100: print(c,'no values' if not v else 'only %d'%len(v)); continue
        y=[b for a,b in v]; x=[a for a,b in v]
        res=[]; xs=[]
        h=15
        for i in range(h,len(y)-h):
            res.append(y[i]-st.median(y[i-h:i+h+1])); xs.append(x[i])
        sd=st.pstdev(res)
        out={}
        for W in (60,180):
            pp=[]
            j=0
            for i in range(len(res)):
                while xs[j]<xs[i]-W: j+=1
                if xs[i]-xs[j]>=W*0.8:
                    w=res[j:i+1]; pp.append(max(w)-min(w))
            out[W]=(st.median(pp),pct(pp,0.99))
        print('%s n=%d resid_sd=%.4f pp60 med=%.3f p99=%.3f pp180 med=%.3f p99=%.3f'%(c,len(res),sd,out[60][0],out[60][1],out[180][0],out[180][1]))
n6=[i for i,x in enumerate(t) if x>=end-21600][0]
analyse(rows[n6:],'last 6 h')
