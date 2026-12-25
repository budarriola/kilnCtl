import pandas as pd,numpy as np,sys,re,os
sys.path.insert(0,'.')
from pp import parse,pairs
ROWS=[ # name, preset, tag, seed, M1 run, ORC run, label
 ('size_90min_3z','size_90min_3z','',2,68,69),
 ('small_tau60_pwr1p5@fitfail','small_tau60_pwr1p5','@fitfail',3,123,124),
 ('small_tau30_pwr0p7','small_tau30_pwr0p7','',1,62,63),
 ('size_20min_1z','size_20min_1z','',5,86,87),
 ('small_tau60_pwr0p7','small_tau60_pwr0p7','',1,62,63),
]
def power(pr,m,run):
    for l in open(f'tr/t/{pr}_{m}.out',errors='replace'):
        if l.startswith(f'HACC_RUN {run} '):
            return [float(x) for x in l.split('power_w')[1].split('energy')[0].split()]
def load(pr,m,run):
    d=pd.read_csv(f'tr/t/{pr}_{m}_{run}.csv')
    key=d.seg*2+d.ramp
    d['ph']=(key!=key.shift()).cumsum()-1
    return d
PH={0:'ramp1',1:'hold600',2:'ramp2',3:'final hold'}
def zones(d): return sorted(int(c[2:]) for c in d.columns if re.fullmatch(r'sp\d+',c))
def windows(d,z,P):
    w=d[d[f'winstart{z}']==1].copy()
    w['base']=w[f'baseon{z}']; w['on']=w[f'onms{z}']
    w['low']=(w.base>0)&(w.base<10000)
    w['pulse']=w.low&(w.on>0)
    w['added']=np.maximum(w.on-w.base,0)
    return w
def report(name,pr,tag,seed,rM,rO,out):
    P=lambda *a: (print(*a),out.append(' '.join(str(x) for x in a)))
    P('=====',name,'seed',seed)
    for who,run in (('M1',rM),('ORACLE',rO)):
        dc=load(pr,'c',run); dn=load(pr,'n',run)
        pw=power(pr,'c',run); nz=zones(dc)
        P('--',who,'run',run,'zones',nz,'power W',pw)
        for z in nz:
            fs=dc[f'sp{z}'].max()
            for lab,d in (('carry',dc),('nocarry',dn)):
                i=d[f'meas{z}'].idxmax(); j=d[f'true{z}'].idxmax()
                P(f'  z{z} {lab:8s} peak meas {d[f"meas{z}"][i]:.2f} C at t={d.t[i]} s (phase {PH.get(d.ph[i])}); peak true {d[f"true{z}"][j]:.2f} C at t={d.t[j]} s; overshoot meas {d[f"meas{z}"][i]-fs:+.2f} C true {d[f"true{z}"][j]-fs:+.2f} C over final sp {fs:.1f}')
            # divergence
            n=min(len(dc),len(dn))
            td=(dc[f'true{z}'].values[:n]-dn[f'true{z}'].values[:n])
            k=np.argmax(np.abs(td)>0.5) if (np.abs(td)>0.5).any() else -1
            ko=np.argmax(dc[f'onms{z}'].values[:n]!=dn[f'onms{z}'].values[:n]) if (dc[f'onms{z}'].values[:n]!=dn[f'onms{z}'].values[:n]).any() else -1
            if ko>=0: P(f'  z{z} first different rendered on-time at t={dc.t[ko]} s (phase {PH.get(dc.ph[ko])}); carry {dc[f"onms{z}"][ko]} ms vs {dn[f"onms{z}"][ko]} ms')
            if k>=0: P(f'  z{z} first true-temperature difference >0.5 C at t={dc.t[k]} s (phase {PH.get(dc.ph[k])}), diff {td[k]:+.2f} C')
            else: P(f'  z{z} true temperature never differs by >0.5 C over the common {n} s')
            P(f'  z{z} max |true diff| over common time {np.abs(td).max():.2f} C at t={dc.t[int(np.abs(td).argmax())]}')
            for ph in sorted(dc.ph.unique()):
                ec=dc[dc.ph==ph]; en=dn[dn.ph==ph]
                if len(en)==0: continue
                P(f'    phase {PH.get(ph)}: carry t {ec.t.iloc[0]}-{ec.t.iloc[-1]} ({len(ec)} s), nocarry t {en.t.iloc[0]}-{en.t.iloc[-1]} ({len(en)} s); true at own phase end carry {ec[f"true{z}"].iloc[-1]:.2f} nocarry {en[f"true{z}"].iloc[-1]:.2f} diff {ec[f"true{z}"].iloc[-1]-en[f"true{z}"].iloc[-1]:+.2f} C; meas at own end diff {ec[f"meas{z}"].iloc[-1]-en[f"meas{z}"].iloc[-1]:+.2f} C')
            # windows
            wc=windows(dc,z,pw); wn=windows(dn,z,pw)
            for ph in sorted(dc.ph.unique()):
                a=wc[wc.ph==ph]; b=wn[wn.ph==ph]
                ec=dc[dc.ph==ph]; en=dn[dn.ph==ph]
                Pw=pw[z]
                Ec=ec[f'relay{z}'].sum()*Pw/1000.0; En=en[f'relay{z}'].sum()*Pw/1000.0
                pu=a[a.pulse]; ab=pu[pu[f'meas{z}']>=pu[f'sp{z}']]
                add=a.added.sum()/1000.0*Pw/1000.0
                pe=pu.on.sum()/1000.0*Pw/1000.0
                abe=ab.on.sum()/1000.0*Pw/1000.0
                P(f'    phase {PH.get(ph)}: windows {len(a)} (nocarry {len(b)}); duty in (0,1/6) windows carry {int(a.low.sum())} ({100*a.low.mean():.1f}%) nocarry {int(b.low.sum())} ({100*b.low.mean():.1f}%); pure carry pulses {len(pu)} = {pe:.1f} kJ; carry-added energy (all windows) {add:.1f} kJ = {100*add/max(Ec,1e-9):.1f}% of phase energy {Ec:.1f} kJ (nocarry phase energy {En:.1f} kJ); pulses with measured>=setpoint: {len(ab)} = {abe:.1f} kJ')
def save_trim(pr,m,run,pw,tag):
    d=load(pr,m,run); os.makedirs('trim',exist_ok=True)
    nzs=zones(d); d['bin']=d.t//60
    cols={'t':('t','first'),'ph':('ph','first')}
    agg={'t':'first','ph':'first'}
    for z in nzs:
        agg.update({f'sp{z}':'mean',f'meas{z}':'max',f'true{z}':'max',f'duty{z}':'mean',f'relay{z}':'sum'})
    g=d.groupby('bin').agg(agg)
    for z in nzs:
        w=d[d[f'winstart{z}']==1].groupby('bin').agg({f'onms{z}':'first',f'baseon{z}':'first',f'carry{z}':'last'})
        g=g.join(w)
    g=g.round(3)
    g.columns=[c.replace('meas','meas_max').replace('true','true_max').replace('sp','sp_mean').replace('duty','duty_mean').replace('relay','relay_on_s') if c not in('t','ph') else c for c in g.columns]
    g.to_csv(f'trim/{tag}_{m}_{run}.csv',index=False)
if __name__=='__main__':
    out=[]
    for name,pr,tag,seed,rM,rO in ROWS:
        report(name,pr,tag,seed,rM,rO,out)
        for m in 'cn':
            for run in (rM,rO): save_trim(pr,m,run,None,pr+tag.replace('@','_'))
    open('report_task1.txt','w').write('\n'.join(out))
