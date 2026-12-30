import csv,sys
PLAN={'brtf6slow':1187,'brtf6nom':1187,'p15n':1215,'p15s':1215}
def L(v):
    d={}
    H='label,end,inject_s,detect_s,guard_dummy'
    cols=['label','end','inject_s','detect_s','delay_s','guard','peak_bot','peak_mid','peak_top','cone_b','cone_m','cone_t','hours','releases']
    for line in open(('C:/wt/capg4b_out/C_dev.csv' if v=='dev' else f'C_m{v}.csv')).read().splitlines()[1:]:
        f=line.split(','); r=dict(zip(cols,f)); s_,z,k_,p,a=r['label'].split('|'); r['zone']=z; r['sched']=s_; r['fault']=k_; r['param']=p; r['at']=a
        d[r['label']]=r
    return d
vs=['dev']+sys.argv[1:]
D={v:L(v) for v in vs}
def peak(r):
    z=int(r['zone'][1]); return float(r['peak_'+['bot','mid','top'][z]]) if r['peak_bot'] else None
def over(r):
    return max([0.0]+[float(r['cone_'+c]) for c in 'bmt'])
def det(r):
    return r['detect_s'] or 'none'
bad={v:[] for v in vs[1:]}; later={v:[] for v in vs[1:]}; changed={v:0 for v in vs[1:]}
for k,dv in D['dev'].items():
    for v in vs[1:]:
        r=D[v][k]
        same=all(r[c]==dv[c] for c in ['end','detect_s','guard','peak_bot','peak_mid','peak_top','cone_b','cone_m','cone_t'])
        if same: continue
        changed[v]+=1
        pd,pv=peak(dv),peak(r)
        why=[]
        if pd is not None and pv is not None and (pv-PLAN[k.split('|')[0]]) > max(0,pd-PLAN[k.split('|')[0]])+5: why.append(f'peak {pv} vs plan {PLAN[k.split("|")[0]]} (dev {pd})')
        if over(r)>over(dv)+0.1: why.append(f'overfire cone {over(r)} vs dev {over(dv)}')
        if dv['detect_s'] and not r['detect_s']: why.append('dev detects, variant never')
        if why: bad[v].append((k,why))
        if (dv['detect_s'] and r['detect_s'] and int(r['detect_s'])>int(dv['detect_s'])) or (dv['detect_s'] and not r['detect_s']): later[v].append(k)
for v in vs[1:]:
    print(v,'rows changed',changed[v],'later',len(later[v]),'BAR VIOLATIONS',len(bad[v]))
    for k,w in bad[v]: print('   ',k,w)
