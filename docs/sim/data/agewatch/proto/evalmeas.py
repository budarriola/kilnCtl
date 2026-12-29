import sys,glob,os; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, agewatch, variants as V, numpy as np
_R=os.environ.get('AW1C_ROOT',r'C:\wt\agewatch_s'); TR=os.path.join(_R,'tr'); OUT=os.path.join(_R,'out')
def series(tag):
    fs=aw.load_fires(os.path.join(OUT,tag+'.txt')); rows=[]
    for f in fs:
        p=os.path.join(TR,f"{tag}_s{f['series']}_f{f['k']}.csv")
        if not os.path.exists(p): continue
        nz=len(f['cone']); zd=V.zdata(tag,f)
        tru=[(1-f['loss']) if (f['lossz']<0 or f['lossz']==z) else 1.0 for z in range(nz)]
        rows.append(dict(f=f,zd=zd,truth=tru,flags=dict(faulted=bool(f['fault'] or f['trips']>0),stopped=bool(f['stop']>0 or not f['fin'])),nz=nz))
    return rows
def run_watch(rows,mode='cons'):
    nz=rows[0]['nz']; w=agewatch.Watch(nz); outs=[]
    for i,r in enumerate(rows):
        ok=w.add(r['zd'],r['flags'])
        p=w.power(mode)
        if w.xref is not None:
            idx=list(w.cand_hist[:len(w.cand)])
            # rows index == hist index while hist <= 40 long
            rt=np.mean([rows[j]['truth'] for j in idx],0); tr=[r['truth'][z]/rt[z] for z in range(nz)]
        else: tr=None
        outs.append(dict(k=r['f']['k'],valid=ok,p=p,truth_rel=tr,f=r['f']))
    return outs,w
