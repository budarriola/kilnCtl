"""AGEWATCH prototype (phase 1): per-firing power estimate against a reference table, history, warning, slow adjustment.
Method "table": per zone, u(T) = s * l_ref(T) + b * dT/dt over 5 min windows (u = applied relay duty, T = reading); l_ref = duty needed at temperature T
learned from the first N_REF valid firings. Power relative to the reference = 1/s. Load (b), supply and cone do not enter."""
import numpy as np, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import aw, variants as V
N_REF=2; N_MED=3; PAIR_TOL=0.07; TOP_FRAC=0.85; SAT_MAX=0.6
class Watch:
    """per zone: None = no measurement (zone at full duty through the climb, too few windows, ...)"""
    def __init__(s,nz):
        s.nz=nz; s.cand=[]; s.cand_hist=[]; s.xref=None; s.hist=[]; s.ref_note=''
    def firing_ok(s, flags, tc_lost): return not (flags.get('faulted') or flags.get('stopped') or tc_lost or flags.get('suspicious'))
    @staticmethod
    def zone_enough(z):
        return len(z['T'])>=15 and (z['T'].max()-z['T'].min())>=250.0 and z['T'].max()>=600.0
    def _pair_dev(s,i,j):
        devs=[]
        for z in range(s.nz):
            zi,zj=s.cand[i][z],s.cand[j][z]
            if not (s.zone_enough(zi) and s.zone_enough(zj)): continue
            lim=min(zi['T'].max(),zj['T'].max())-30.0
            x=V.fit_table_ref([zi]); r=V.fit_table({k:(v[zj['T']<=lim] if k!='sat' else v) for k,v in zj.items()},x)
            if r is None: continue
            devs.append(np.log(r))
        return 9.0 if not devs else abs(float(np.mean(devs)))
    def _try_ref(s):
        n=len(s.cand)
        if n<N_REF: return
        if n==N_REF and s._pair_dev(0,1)>PAIR_TOL: return
        s.ref_note='%d firings'%n
        s.xref=[]; s.ttop=[]
        for z in range(s.nz):
            zs=[c[z] for c in s.cand]
            s.ttop.append(min((q['T'].max() if len(q['T']) else 0.0) for q in zs))
            s.xref.append(V.fit_table_ref(zs,robust=(n>2)) if all(s.zone_enough(q) for q in zs) else None)
        for k,zd in enumerate(s.cand):
            h=s.hist[s.cand_hist[k]]; h['s']=[None if s.xref[z] is None else V.fit_table(zd[z],s.xref[z]) for z in range(s.nz)]; h['ref']=True
    def add(s, zd, flags):
        meas=[s.zone_enough(zd[z]) and (s.xref is None or zd[z]['T'].max()>=TOP_FRAC*s.ttop[z]) and zd[z]['sat']<=SAT_MAX for z in range(s.nz)]
        ok=s.firing_ok(flags,zd['tc_lost']) and any(meas)
        rec=dict(valid=ok,s=[None]*s.nz,ref=False,sat=[zd[z]['sat'] for z in range(s.nz)])
        s.hist.append(rec)
        if ok and s.xref is None:
            s.cand.append(zd); s.cand_hist.append(len(s.hist)-1); s._try_ref()
        elif ok:
            rec['s']=[None if (s.xref[z] is None or not meas[z]) else V.fit_table(zd[z],s.xref[z]) for z in range(s.nz)]
            if all(v is None for v in rec['s']): rec['valid']=False
        s.hist=s.hist[-40:]
        return rec['valid']
    def post(s):
        return [h for h in s.hist if h['valid'] and not h['ref'] and any(v is not None for v in h['s'])]
    def power(s,mode='cons'):
        """per zone (p, sigma) or None against the reference. 'cons': the higher of the last two valid firings after the reference (a single odd firing,
        e.g. an open lid, is never shown as ageing); with one firing after the reference that firing alone (provisional). 'med3': median of the last three."""
        vh=s.post()
        if s.xref is None or not vh: return None
        res=[]
        for z in range(s.nz):
            ps=np.array([1.0/h['s'][z] for h in vh if h['s'][z] is not None])
            if len(ps)==0: res.append(None); continue
            if mode=='cons': p=float(ps[-2:].max()); n=min(2,len(ps))
            else: p=float(np.median(ps[-3:])); n=min(3,len(ps))
            res.append((p, 0.05/np.sqrt(n)+(0.5*float(np.ptp(ps[-3:])) if len(ps)>1 else 0.03)))
        return res
    def kiln(s,mode='cons'):
        p=s.power(mode)
        if p is None: return None
        v=[x[0] for x in p if x is not None]
        return float(np.mean(v)) if v else None

class Adjuster:
    """Slow adjustment: scale (stored model K, loss alpha/beta, gains) by the measured power, small bounded steps, only after agreeing firings, one step back."""
    STEP=0.05; BAND=0.05; AGREE=0.06; LO=0.6; HI=1.0; NEED=3; DEV_BACK=0.10
    def __init__(s,nz):
        s.nz=nz; s.w=Watch(nz); s.applied=[1.0]*nz; s.prev=None; s.freeze=0; s.pending_check=False; s.log=[]; s.last_target=[1.0]*nz
    def after_firing(s, zd, flags):
        """returns the applied scales (absolute, against the autotune values)"""
        valid=s.w.add(zd,flags)
        if s.freeze>0: s.freeze-=1
        if not valid or s.w.xref is None: return list(s.applied)
        vh=s.w.post()
        if not vh: return list(s.applied)
        if s.pending_check and s.prev is not None:
            devs=[abs(1.0/vh[-1]['s'][z]-s.last_target[z]) for z in range(s.nz) if vh[-1]['s'][z] is not None]
            s.pending_check=False
            if devs and max(devs)>s.DEV_BACK: s.applied=list(s.prev); s.prev=None; s.freeze=3; s.log.append('stepback'); return list(s.applied)
        if s.freeze>0 or len(vh)<s.NEED: return list(s.applied)
        new=list(s.applied); changed=False; tgt=list(s.applied)
        for z in range(s.nz):
            ps=[1.0/h['s'][z] for h in vh[-s.NEED:] if h['s'][z] is not None]
            if len(ps)<s.NEED: continue
            med=float(np.median(ps)); tgt[z]=med
            if max(abs(x-med) for x in ps)>s.AGREE: continue
            want=min(s.HI,max(s.LO,med))
            if abs(want-s.applied[z])<s.BAND: continue
            new[z]=s.applied[z]+max(-s.STEP,min(s.STEP,want-s.applied[z])); changed=True
        if changed:
            s.prev=list(s.applied); s.applied=new; s.pending_check=True; s.last_target=tgt; s.log.append('step')
        return list(s.applied)
